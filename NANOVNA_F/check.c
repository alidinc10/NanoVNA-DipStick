/*
 * DipStick for the original NanoVNA-F: hardware check.
 *
 * It starts, draws one screen and reports what it finds, so the screen can be photographed and
 * posted. It does not measure, it does not start the signal chips, and it never writes to the
 * unit's flash or to its update drive. GPL v3 or later, like DipStick.
 *
 * NEVER RUN ON A REAL UNIT YET. The wiring comes from the maker's public source
 * (github.com/flyoob/NanoVNA-F, GPL v3, by BH5HNU): keys PC7/PC8/PC9, screen on the parallel bus,
 * pressure touch chip on PB3/PB4/PB5 with select PD6 and its "pen" line on PB6, the signal chips'
 * I2C bus on PB8 (clock) and PB9 (data), sound chip reset PB11, battery PC0, buzzer PA10.
 */
#include <string.h>
#include "hw.h"

#define SCB_VTOR   REG(0xE000ED08)
#define SCB_CPUID  REG(0xE000ED00)
#define NVIC_ICER(n) REG(0xE000E180 + 4 * (n))
#define NVIC_ICPR(n) REG(0xE000E280 + 4 * (n))
#define SYST_CSR   REG(0xE000E010)
#define FLASH_KB   (*(volatile uint16_t *)0x1FFFF7E0)
#define RCC_CFGR   REG(0x40021004)

#ifndef F_CHECK_VERSION
#define F_CHECK_VERSION "?"
#endif

/* ---- I2C by hand on PB8 (clock) and PB9 (data), open drain, about 50 kHz ---- */
#define SCL 8
#define SDA 9
static void i2c_wait(void) { udelay(10); }
static void i2c_start(void) { PIN_HI(GPIOB, SDA); PIN_HI(GPIOB, SCL); i2c_wait(); PIN_LO(GPIOB, SDA); i2c_wait(); PIN_LO(GPIOB, SCL); i2c_wait(); }
static void i2c_stop(void)  { PIN_LO(GPIOB, SDA); i2c_wait(); PIN_HI(GPIOB, SCL); i2c_wait(); PIN_HI(GPIOB, SDA); i2c_wait(); }
static int i2c_send(uint8_t v) {                 /* 1 = the chip answered */
  for (int b = 7; b >= 0; b--) {
    PIN_SET(GPIOB, SDA, (v >> b) & 1); i2c_wait();
    PIN_HI(GPIOB, SCL); i2c_wait(); PIN_LO(GPIOB, SCL);
  }
  PIN_HI(GPIOB, SDA); i2c_wait();                /* let go of the data line */
  PIN_HI(GPIOB, SCL); i2c_wait();
  int ack = !((G_IDR(GPIOB) >> SDA) & 1);
  PIN_LO(GPIOB, SCL); i2c_wait();
  return ack;
}
/* Only asks "is anyone at this address": no register is read or written */
static int i2c_present(uint8_t addr) {
  i2c_start();
  int ack = i2c_send((uint8_t)(addr << 1));
  i2c_stop();
  return ack;
}
/* 1 = both lines rest high, as a working bus does */
static int i2c_idle(void) { uint32_t v = G_IDR(GPIOB); return ((v >> SCL) & 1) && ((v >> SDA) & 1); }

/* ---- drawing ---- */
#define LINE 30
static int row_y;
static void row(const char *label, const char *value, uint16_t colour) {
  fill(0, row_y - 4, LCD_W, LINE, C_BG);
  text(16, row_y, &dt_font_body, C_MUTED, C_BG, 0, label);
  text(LCD_W - 16, row_y, &dt_font_body, colour, C_BG, 2, value);   /* the bold body font has no lower case */
  row_y += LINE;
}
static const char *found(int yes) { return yes ? "yanıt verdi" : "yanıt yok"; }
static char *add(char *p, const char *s) { while ((*p = *s++)) p++; return p; }

__attribute__((noreturn)) void fault_show(const uint32_t *frame) {
  char b[40] = "adres ", *p = b + 6;
  if ((uint32_t)frame >= 0x20000000u && (uint32_t)frame <= 0x20007FE0u) p = fmt_hex(p, frame[6], 8);
  memcpy(p, " neden ", 7);
  fmt_hex(p + 7, REG(0xE000ED28), 8);
  fill(0, 0, LCD_W, LCD_H, C_BG);
  text(LCD_W / 2, 320, &dt_font_big, C_BAD, C_BG, 1, "Kontrol durdu");
  text(LCD_W / 2, 370, &dt_font_body, C_TEXT, C_BG, 1, b);
  text(LCD_W / 2, 420, &dt_font_body, C_MUTED, C_BG, 1, "Lütfen bu ekranın fotoğrafını paylaşın.");
  for (;;) delay_ms(100);
}

int main(void) {
  __asm volatile ("cpsid i");
  for (int n = 0; n < 3; n++) { NVIC_ICER(n) = 0xFFFFFFFF; NVIC_ICPR(n) = 0xFFFFFFFF; }
  SYST_CSR = 0;
  SCB_VTOR = 0x08010000;
  uint32_t cfgr_boot = RCC_CFGR;                 /* the clock plan the bootloader left */
  int xtal = hw_clock_init();
  hw_gpio_init();
  lcd_init();                                    /* reads the screen's ID; the screen itself is left as the bootloader set it */
  time_init();
  bat_init();
  touch_init();
  pin_mode(GPIOB, 6, PM_IN);                     /* the touch chip's "pen" line */

  /* Signal chips: release the sound chip's reset as the stock firmware does, then ask who is on the bus */
  PIN_LO(GPIOB, 11); pin_mode(GPIOB, 11, PM_OUT2); delay_ms(10);
  PIN_HI(GPIOB, 11); delay_ms(20);
  PIN_HI(GPIOB, SCL); PIN_HI(GPIOB, SDA);
  pin_mode(GPIOB, SCL, 0x6); pin_mode(GPIOB, SDA, 0x6);   /* open drain, slow edge */
  delay_ms(2);
  int bus_ok = i2c_idle();
  i2c_stop();
  int si = bus_ok && i2c_present(0x60), aic = bus_ok && i2c_present(0x18), ctp = bus_ok && i2c_present(0x38);
  int ghost = bus_ok && i2c_present(0x7E);       /* nothing lives here: an answer means the bus reading is not to be trusted */

  char b[64], *p;
  fill(0, 0, LCD_W, LCD_H, C_BG);
  /* A frame on the very edge and a colour in each corner: shows the picture's size and which way up it is */
  fill(0, 0, LCD_W, 2, C_ACCENT); fill(0, LCD_H - 2, LCD_W, 2, C_ACCENT);
  fill(0, 0, 2, LCD_H, C_ACCENT); fill(LCD_W - 2, 0, 2, LCD_H, C_ACCENT);
  fill(2, 2, 28, 28, RGB(255, 0, 0));                         /* top left: red */
  fill(LCD_W - 30, 2, 28, 28, RGB(0, 255, 0));                /* top right: green */
  fill(2, LCD_H - 30, 28, 28, RGB(0, 0, 255));                /* bottom left: blue */
  fill(LCD_W - 30, LCD_H - 30, 28, 28, RGB(255, 255, 255));   /* bottom right: white */

  text(LCD_W / 2, 44, &dt_font_big, C_ACCENT, C_BG, 1, "NanoVNA-F için DipStick");
  text(LCD_W / 2, 84, &dt_font_body, C_TEXT, C_BG, 1, "Donanım kontrolü " F_CHECK_VERSION ": ölçüm yapmaz");
  text(LCD_W / 2, 112, &dt_font_small, C_MUTED, C_BG, 1, "Köşeler: sol üst kırmızı, sağ üst yeşil,");
  text(LCD_W / 2, 134, &dt_font_small, C_MUTED, C_BG, 1, "sol alt mavi, sağ alt beyaz");

  row_y = 176;
  row("Saat kristali", xtal ? "çalışıyor" : "ÇALIŞMIYOR", xtal ? C_GOOD : C_BAD);
  p = fmt_hex(b, SCB_CPUID, 8); *p++ = ' '; *p++ = ' '; p = fmt_int(p, FLASH_KB); memcpy(p, " KB", 4);
  row("İşlemci / flash", b, C_TEXT);
  fmt_hex(b, cfgr_boot, 8);
  row("Başlangıç saat planı", b, C_TEXT);
  p = fmt_hex(b, lcd_id[0], 2); *p++ = ' '; p = fmt_hex(p, lcd_id[1], 2); *p++ = ' '; fmt_hex(p, lcd_id[2], 2);
  row("Ekran ID", b, C_TEXT);
  row("Çip veri yolu", !bus_ok ? "düşükte takılı" : ghost ? "güvenilmez" : "boşta, iyi", bus_ok && !ghost ? C_GOOD : C_BAD);
  row("Sinyal kaynağı (60)", found(si), si ? C_GOOD : C_BAD);
  row("Alıcı çipi (18)", found(aic), aic ? C_GOOD : C_BAD);
  row("Dokunma çipi (38)", found(ctp), C_TEXT);
  int live_y = row_y;

  text(LCD_W / 2, LCD_H - 150, &dt_font_small, C_MUTED, C_BG, 1, "Her tuşa basın ve ekrana birkaç yere");
  text(LCD_W / 2, LCD_H - 128, &dt_font_small, C_MUTED, C_BG, 1, "dokunun, fotoğrafı 52 numaralı konuya koyun.");
  text(LCD_W / 2, LCD_H - 96, &dt_font_small, C_MUTED, C_BG, 1, "Cihaza hiçbir şey yazılmadı. Geri dönmek için:");
  text(LCD_W / 2, LCD_H - 74, &dt_font_small, C_MUTED, C_BG, 1, "açarken orta tuşa basılı tutun ve stok");
  text(LCD_W / 2, LCD_H - 52, &dt_font_small, C_MUTED, C_BG, 1, "update.bin ve update.all'u sürücüye kopyalayın.");

  int seen = 0, touches = 0, was = 0, lx = 0, ly = 0, pen_low_seen = 0;
  for (;;) {
    int k = buttons();
    seen |= k;
    int x = 0, y = 0, t = touch_raw(&x, &y);
    if (t) { lx = x; ly = y; if (!was) touches++; }
    was = t;
    int pen = (G_IDR(GPIOB) >> 6) & 1;
    if (!pen) pen_low_seen = 1;

    row_y = live_y;
    p = b;
    p = add(p, k & BTN_LEFT ? "SOL" : "sol"); p = add(p, " ");
    p = add(p, k & BTN_MID ? "ORTA" : "orta"); p = add(p, " ");
    p = add(p, k & BTN_RIGHT ? "SAĞ" : "sağ");
    row("Basılı tuşlar", b, k ? C_ACCENT : C_TEXT);
    p = b;
    p = add(p, seen & BTN_LEFT ? "SOL " : "- ");
    p = add(p, seen & BTN_MID ? "ORTA " : "- ");
    p = add(p, seen & BTN_RIGHT ? "SAĞ" : "-");
    row("Görülen tuşlar", b, seen == 7 ? C_GOOD : C_TEXT);
    if (t) { p = fmt_int(b, x); *p++ = ' '; *p++ = ','; *p++ = ' '; fmt_int(p, y); }
    else add(b, "basılmadı");
    row("Şu an basınçlı dokunma", b, t ? C_ACCENT : C_TEXT);
    p = fmt_int(b, touches); p = add(p, " dokunma, son ");
    p = fmt_int(p, lx); *p++ = ','; fmt_int(p, ly);
    row("Dokunma sayısı", b, touches ? C_GOOD : C_TEXT);
    p = add(b, pen ? "yüksek" : "DÜŞÜK");
    add(p, pen_low_seen ? "  (düştü)" : "  (hiç düşmedi)");
    row("Kalem hattı", b, C_TEXT);
    p = fmt_int(b, bat_pin_mv()); memcpy(p, " mV", 4);
    row("Pil pini", b, C_TEXT);
    p = fmt_int(b, (int32_t)(now_ms() / 1000u)); memcpy(p, " s", 3);
    row("Çalışma süresi", b, C_TEXT);
    delay_ms(120);
  }
}
