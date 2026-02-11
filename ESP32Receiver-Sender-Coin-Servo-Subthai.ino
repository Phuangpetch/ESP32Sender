#include <TFT_eSPI.h>                  // ใช้ไลบรารีจอ TFT_eSPI
TFT_eSPI tft;                         // สร้างอ็อบเจ็กต์จอ TFT

/*  ========================== WIRING SUMMARY (ESP32 <-> UNO + TFT TOUCH) ==========================
    1) ESP32 <-> Arduino UNO (UART สื่อสารกัน)
       - ESP32 TX2 (GPIO17)  -> UNO RX (D3)   [UNO SoftwareSerial RX=3]
       - ESP32 RX2 (GPIO16)  <- UNO TX (D4)   [UNO SoftwareSerial TX=4]
       - ESP32 GND           <-> UNO GND      (กราวด์ต้องร่วมกัน)

       หมายเหตุ:
       - โค้ดนี้ใช้ Serial2 บน ESP32 (RX=16, TX=17) ที่ความเร็ว 57600
       - ถ้ารับ-ส่งกลับด้าน ให้สลับสาย TX/RX (TX ต่อ RX เสมอ)

    2) ESP32 <-> TFT + Touch (ขึ้นอยู่กับรุ่นจอ/บอร์ด)
       - การต่อขาจอ TFT_eSPI ไม่ได้กำหนดในโค้ดนี้โดยตรง
         เพราะ TFT_eSPI ใช้ไฟล์ตั้งค่า (User_Setup.h หรือ User_Setup_Select.h)
       - ให้ต่อสายตามคู่มือจอของคุณ และตั้งค่าขาใน TFT_eSPI ให้ถูกต้อง

       Touch:
       - โค้ดนี้ใช้ tft.getTouchRaw(&rx,&ry) ซึ่งต้องเปิดใช้ Touch ใน TFT_eSPI setup
       - ค่าคาลิเบรชัน RAW_* ด้านล่างมาจากการวัดของคุณ (ใช้แมปเป็นพิกัดจอ)

    3) ไฟเลี้ยง
       - TFT/Touch ใช้ไฟตามสเปกของจอ (หลายรุ่นเป็น 3.3V logic)
       - ต้องต่อ GND ร่วมกับ ESP32 เสมอ
  ==========================================================================================
*/ // ปิดบล็อกสรุปการต่อสาย

// ================= UART (UNO) ================= // ส่วนสื่อสาร UART กับ Arduino UNO
static const int UART_RX_PIN = 16;            // กำหนดขา RX ของ Serial2 (รับจาก UNO TX)
static const int UART_TX_PIN = 17;            // กำหนดขา TX ของ Serial2 (ส่งไป UNO RX)
static const uint32_t UART_BAUD = 57600;      // ความเร็วบอดเรต UART ต้องตรงกับฝั่ง UNO

char uartBuf[32];                             // บัฟเฟอร์เก็บข้อความที่รับทาง UART ทีละบรรทัด
uint8_t uartLen = 0;                          // ความยาวข้อความที่รับแล้วในบัฟเฟอร์

// ================= STATE ================= // สถานะการทำงานของหน้าจอ
enum {                                        // ประกาศชนิด enum แบบไม่ตั้งชื่อ
  STATE_IDLE,                                 // สถานะพร้อมกดซื้อ (ถ้าเงินพอ)
  STATE_WAIT_DISPENSE                         // สถานะรอเครื่องจ่ายยา (ล็อกปุ่ม)
};                                            // จบ enum
static uint8_t uiState = STATE_IDLE;          // ตัวแปรเก็บสถานะเริ่มต้นเป็น IDLE

// ---------- Screen ---------- // ขนาดหน้าจอ
static const int16_t SCR_W = 480;             // ความกว้างหน้าจอพิกเซล
static const int16_t SCR_H = 320;             // ความสูงหน้าจอพิกเซล

// ---------- RAW calibration ---------- // ค่าคาลิเบรชันทัชแบบ RAW ที่วัดมาแล้ว
static const int32_t RAW_X_BOTTOM = 319;      // ค่า rawX ใกล้ขอบล่าง
static const int32_t RAW_X_TOP    = 3551;     // ค่า rawX ใกล้ขอบบน
static const int32_t RAW_Y_RIGHT  = 448;      // ค่า rawY ใกล้ขอบขวา
static const int32_t RAW_Y_LEFT   = 3817;     // ค่า rawY ใกล้ขอบซ้าย

static const uint16_t RAW_DEBOUNCE_MS = 20;   // หน่วงกันเด้งของทัช (มิลลิวินาที)
static uint32_t lastDrawMs = 0;               // เวลาแตะครั้งล่าสุดเพื่อดีบาวซ์

// ================= UI style ================= // สีและสไตล์หน้าจอ
static const uint16_t UI_BG        = TFT_WHITE;      // สีพื้นหลัง
static const uint16_t UI_LINE      = TFT_BLUE;       // สีเส้นกรอบ
static const uint16_t UI_TEXT      = TFT_BLUE;       // สีข้อความหลัก
static const uint16_t UI_TEXT_DIM  = TFT_NAVY;       // สีข้อความรอง
static const uint16_t UI_PRESSFILL = TFT_CYAN;       // สีปุ่มตอนกด
static const uint16_t UI_LOCKFILL  = TFT_LIGHTGREY;  // สีปุ่มตอนล็อก/กดไม่ได้

static int32_t g_price_baht = 10;              // ราคาต่อ 1 ครั้ง (บาท)
static int32_t g_coin_baht  = 0;               // เงินที่มีอยู่ (รับจาก UNO ผ่าน UART)

// ================= BUTTON ================= // โครงสร้างปุ่มยา
struct Btn {                                   // ประกาศ struct ปุ่ม
  int16_t x, y, w, h;                          // ตำแหน่งและขนาดปุ่ม
  uint8_t id;                                  // หมายเลขยา (1..6)
};                                             // จบ struct
static Btn btns[6];                            // อาเรย์ปุ่ม 6 ปุ่ม
static int8_t lastPressed = -1;                // จำปุ่มที่กดล่าสุด (กันกดซ้ำรัว)

// ================= HELPERS ================= // ฟังก์ชันช่วยคำนวณ
static int32_t clamp32(int32_t v, int32_t lo, int32_t hi) { // จำกัดค่า v ให้อยู่ระหว่าง lo..hi
  if (v < lo) return lo;                       // ถ้าน้อยกว่า lo ให้คืน lo
  if (v > hi) return hi;                       // ถ้ามากกว่า hi ให้คืน hi
  return v;                                    // ถ้าอยู่ในช่วง ให้คืนค่าเดิม
}                                              // จบ clamp32

static int16_t mapToScreenX(int32_t rawY) {    // แปลงค่า rawY เป็นพิกัด X บนหน้าจอ
  rawY = clamp32(rawY, RAW_Y_RIGHT, RAW_Y_LEFT); // บีบค่า rawY ให้อยู่ในช่วงที่คาลิเบรต
  return (int16_t)((SCR_W - 1) -               // กลับทิศแกน X ให้ตรงกับจอ
                   ((rawY - RAW_Y_RIGHT) * (SCR_W - 1)) / // สเกลจากช่วง raw ไปช่วงจอ
                   (RAW_Y_LEFT - RAW_Y_RIGHT));           // หารด้วยช่วง rawY ทั้งหมด
}                                              // จบ mapToScreenX

static int16_t mapToScreenY(int32_t rawX) {    // แปลงค่า rawX เป็นพิกัด Y บนหน้าจอ
  rawX = clamp32(rawX, RAW_X_BOTTOM, RAW_X_TOP); // บีบค่า rawX ให้อยู่ในช่วงที่คาลิเบรต
  return (int16_t)((SCR_H - 1) -               // กลับทิศแกน Y ให้ตรงกับจอ
                   ((rawX - RAW_X_BOTTOM) * (SCR_H - 1)) / // สเกลจากช่วง raw ไปช่วงจอ
                   (RAW_X_TOP - RAW_X_BOTTOM));           // หารด้วยช่วง rawX ทั้งหมด
}                                              // จบ mapToScreenY

static bool canBuy() {                         // เช็คว่าตอนนี้กดซื้อได้ไหม
  return (uiState == STATE_IDLE) && (g_coin_baht >= g_price_baht); // ต้องอยู่ IDLE และเงินพอ
}                                              // จบ canBuy

// ================= UI ================= // ฟังก์ชันวาดหน้าจอ
static void drawCenteredText(const char* s, int16_t cx, int16_t cy, // วาดข้อความกึ่งกลาง
                             uint8_t size, uint16_t fg, uint16_t bg) { // กำหนดขนาดและสี
  tft.setTextSize(size);                     // ตั้งขนาดตัวอักษร
  tft.setTextColor(fg, bg);                  // ตั้งสีตัวอักษรและพื้นหลัง
  tft.setTextDatum(MC_DATUM);                // ตั้งจุดอ้างอิงกลางข้อความ
  tft.drawString(s, cx, cy);                 // วาดสตริงที่ตำแหน่งกลาง
}                                            // จบ drawCenteredText

static void drawTopPanel() {                  // วาดหน้าจอส่วนบนทั้งหมด
  tft.fillScreen(UI_BG);                      // ล้างหน้าจอด้วยสีพื้นหลัง
  tft.drawRect(0, 0, SCR_W, SCR_H, UI_LINE);  // วาดกรอบสี่เหลี่ยมรอบจอ

  drawCenteredText("Insert your coin", SCR_W / 2, 48, 2, UI_TEXT, UI_BG); // ข้อความแนะนำหยอดเหรียญ

  char buf[32];                               // บัฟเฟอร์สำหรับ sprintf
  sprintf(buf, "Price : %ld bath", g_price_baht); // สร้างข้อความราคา
  drawCenteredText(buf, SCR_W / 2, 86, 2, UI_TEXT_DIM, UI_BG); // แสดงราคา

  sprintf(buf, "Coin : %ld bath", g_coin_baht);   // สร้างข้อความเงินที่มี
  drawCenteredText(buf, SCR_W / 2, 126, 2, UI_TEXT_DIM, UI_BG); // แสดงเงินที่มี
}                                              // จบ drawTopPanel

static void updateCoinLine() {                 // อัปเดตเฉพาะบรรทัดเงิน (ไม่วาดทั้งจอ)
  tft.fillRect(0, 108, SCR_W, 40, UI_BG);      // ลบพื้นที่บรรทัด Coin เดิม
  char buf[32];                                 // บัฟเฟอร์สำหรับ sprintf
  sprintf(buf, "Coin : %ld bath", g_coin_baht); // สร้างข้อความเงินใหม่
  drawCenteredText(buf, SCR_W / 2, 126, 2, UI_TEXT_DIM, UI_BG); // วาดข้อความเงินใหม่
}                                              // จบ updateCoinLine

static void drawButton(uint8_t i, bool pressed) { // วาดปุ่มลำดับ i พร้อมสถานะกด/ไม่กด
  bool enabled = canBuy();                     // เช็คว่าปุ่มควรกดได้ไหม (ทุกปุ่มใช้เงื่อนไขเดียวกัน)
  uint16_t fill = enabled                      // เลือกสีพื้นปุ่มตามสถานะ
                  ? (pressed ? UI_PRESSFILL : UI_BG) // ถ้ากดได้: กด=สีฟ้า, ไม่กด=พื้นขาว
                  : UI_LOCKFILL;               // ถ้ากดไม่ได้: สีเทาล็อก

  tft.fillRoundRect(btns[i].x + 1, btns[i].y + 1, // เติมสีภายในปุ่ม (เว้นขอบ)
                    btns[i].w - 2, btns[i].h - 2, 14, fill); // มุมโค้ง 14
  tft.drawRoundRect(btns[i].x, btns[i].y,        // วาดกรอบปุ่ม
                    btns[i].w, btns[i].h, 14, UI_LINE); // มุมโค้ง 14

  char label[20];                              // บัฟเฟอร์ข้อความชื่อปุ่ม
  sprintf(label, "Medicine %d", btns[i].id);   // สร้างข้อความ Medicine n
  drawCenteredText(label,                      // วาดข้อความกลางปุ่ม
                   btns[i].x + btns[i].w / 2,  // ตำแหน่ง X กลางปุ่ม
                   btns[i].y + btns[i].h / 2,  // ตำแหน่ง Y กลางปุ่ม
                   1, UI_TEXT, fill);          // ขนาด 1 สีข้อความ/พื้นตาม fill
}                                              // จบ drawButton

static void redrawButtons() {                  // วาดปุ่มทั้งหมดใหม่
  for (uint8_t i = 0; i < 6; i++) drawButton(i, false); // วาดทุกปุ่มแบบไม่กด
  lastPressed = -1;                             // รีเซ็ตปุ่มที่กดล่าสุด
}                                               // จบ redrawButtons

static void initButtons() {                    // กำหนดตำแหน่งปุ่ม 6 ปุ่ม (2 แถว 3 คอลัมน์)
  int sx = 60, sy = 160, w = 120, h = 60, gx = 20, gy = 20; // ค่าตั้งต้นตำแหน่งและระยะห่าง
  uint8_t idx = 0;                             // ตัวนับ index สำหรับใส่ปุ่ม
  for (int r = 0; r < 2; r++) {                // วนแถว 0..1
    for (int c = 0; c < 3; c++) {              // วนคอลัมน์ 0..2
      btns[idx++] = {                          // ใส่ข้อมูลปุ่มลงอาเรย์แล้วเพิ่ม idx
        (int16_t)(sx + c * (w + gx)),          // x = เริ่ม + คอลัมน์*(กว้าง+ช่องว่าง)
        (int16_t)(sy + r * (h + gy)),          // y = เริ่ม + แถว*(สูง+ช่องว่าง)
        (int16_t)w,                            // ความกว้างปุ่ม
        (int16_t)h,                            // ความสูงปุ่ม
        (uint8_t)idx                           // id ปุ่ม = idx (หลัง idx++ ทำงานไปแล้วจะได้ 1..6)
      };                                       // จบกำหนดปุ่มหนึ่งอัน
    }                                          // จบ for คอลัมน์
  }                                            // จบ for แถว
  redrawButtons();                              // วาดปุ่มทั้งหมดหลังตั้งค่า
}                                              // จบ initButtons

// ================= UART ================= // ส่วนรับข้อมูลยอดเงินจาก UNO
static void handleUartLine(const char* line) { // ประมวลผลข้อความ 1 บรรทัดจาก UART
  if (line[0] == 'U') {                        // ถ้าขึ้นต้นด้วย U แปลว่าเป็นยอดเงินรวม
    int total = 0;                             // ตัวแปรรับยอดเงิน
    if (sscanf(line, "U %d", &total) == 1) {   // อ่านรูปแบบ "U <number>"
      Serial.print("[UART] RX TOTAL=");        // debug แสดงยอดที่รับ
      Serial.println(total);                   // พิมพ์ยอดเงินที่รับ

      g_coin_baht = total;                     // อัปเดตเงินที่มีบนหน้าจอ
      uiState = STATE_IDLE;                    // กลับสถานะพร้อม (ให้กดได้ถ้าเงินพอ)

      updateCoinLine();                        // อัปเดตบรรทัด Coin
      redrawButtons();                         // วาดปุ่มใหม่ (เผื่อล็อก/ปลดล็อกตามเงิน)

      Serial.println("[STATE] READY");         // debug แจ้งว่าพร้อมแล้ว
    }                                          // จบ if sscanf
  }                                            // จบ if line[0]=='U'
}                                              // จบ handleUartLine

static void pollUart() {                       // อ่าน UART แบบสะสมเป็นบรรทัด
  while (Serial2.available()) {                // ถ้ามีข้อมูลใน Serial2
    char c = Serial2.read();                   // อ่านตัวอักษร 1 ตัว
    if (c == '\n') {                           // ถ้าเจอจบบรรทัด
      uartBuf[uartLen] = 0;                    // ปิดสตริงด้วย null
      handleUartLine(uartBuf);                 // ส่งไปประมวลผล
      uartLen = 0;                             // รีเซ็ตความยาวเพื่อรับบรรทัดใหม่
    } else if (uartLen < sizeof(uartBuf) - 1) { // ถ้ายังมีพื้นที่ในบัฟเฟอร์
      uartBuf[uartLen++] = c;                  // เก็บตัวอักษรแล้วเพิ่มความยาว
    }                                          // จบ else if
  }                                            // จบ while
}                                              // จบ pollUart

// ================= BUY ================= // ส่วนส่งคำสั่งซื้อไป UNO
static void onMedicinePressed(uint8_t id) {    // เรียกเมื่อกดปุ่มยา
  if (!canBuy()) {                             // ถ้ากดซื้อไม่ได้ (เงินไม่พอหรือกำลังรอ)
    Serial.println("[UI] PRESS IGNORED");      // debug บอกว่าเมินการกด
    return;                                    // ออก
  }                                            // จบ if canBuy

  uiState = STATE_WAIT_DISPENSE;               // เปลี่ยนสถานะเป็นรอจ่าย (ล็อกปุ่ม)
  redrawButtons();                              // วาดปุ่มใหม่ให้เป็นสีล็อก

  Serial.print("[BUY] REQUEST MED=");          // debug ขอซื้อยา
  Serial.println(id);                          // แสดงหมายเลขยา
  Serial.println("[STATE] WAIT DISPENSE");     // debug แจ้งว่ารอการจ่าย

  Serial2.print("B ");                         // ส่งคำสั่ง B ไป UNO
  Serial2.print(id);                           // ส่งเลขยา
  Serial2.print("\n");                         // ปิดบรรทัดให้ UNO แยกข้อความได้
}                                              // จบ onMedicinePressed

// ================= SETUP / LOOP ================= // ส่วนเริ่มระบบและวนลูป
void setup() {                                 // ฟังก์ชัน setup ทำครั้งเดียว
  Serial.begin(115200);                        // เปิด Serial Monitor ที่ 115200 สำหรับ debug
  Serial2.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN); // เปิด Serial2 ตามขาที่กำหนด

  tft.init();                                  // เริ่มต้นจอ TFT
  tft.setRotation(1);                          // หมุนจอแนวนอน (rotation=1)

  drawTopPanel();                               // วาดหน้าจอส่วนบน
  initButtons();                                // สร้างและวาดปุ่ม 6 ปุ่ม

  Serial.println("[SYSTEM] ESP32 READY");      // debug ระบบพร้อม
}                                              // จบ setup

void loop() {                                  // ฟังก์ชัน loop ทำซ้ำตลอด
  pollUart();                                  // เช็ค UART ว่ามียอดเงินอัปเดตจาก UNO ไหม

  uint16_t rx, ry;                             // ตัวแปรรับค่า touch raw
  if (!tft.getTouchRaw(&rx, &ry)) return;      // ถ้าไม่ได้แตะจอ ให้จบ loop รอบนี้ทันที

  uint32_t now = millis();                     // อ่านเวลาปัจจุบัน
  if (now - lastDrawMs < RAW_DEBOUNCE_MS) return; // ถ้าแตะถี่เกิน ให้ข้าม (กันเด้ง)
  lastDrawMs = now;                            // บันทึกเวลาแตะล่าสุด

  int16_t x = mapToScreenX(ry);                // แปลง rawY เป็นพิกัด X (สลับแกนตามคาลิเบรต)
  int16_t y = mapToScreenY(rx);                // แปลง rawX เป็นพิกัด Y (สลับแกนตามคาลิเบรต)

  for (uint8_t i = 0; i < 6; i++) {            // วนเช็คว่าพิกัดอยู่ในปุ่มไหน
    if (x >= btns[i].x && x <= btns[i].x + btns[i].w && // เช็คขอบเขตแกน X
        y >= btns[i].y && y <= btns[i].y + btns[i].h) { // เช็คขอบเขตแกน Y

      if (i != lastPressed) {                  // กันการกดซ้ำจากการแตะค้าง/สัญญาณเด้ง
        drawButton(i, true);                   // วาดปุ่มให้เป็นสถานะกด
        lastPressed = i;                       // จำว่าปุ่มนี้ถูกกดล่าสุด
        onMedicinePressed(btns[i].id);         // เรียกฟังก์ชันส่งคำสั่งซื้อไป UNO
      }                                        // จบ if กันกดซ้ำ
      break;                                   // เจอปุ่มแล้วออกจากลูป
    }                                          // จบ if อยู่ในปุ่ม
  }                                            // จบ for เช็คปุ่ม
}                                              // จบ loop
