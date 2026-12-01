// SpaceDemo.ino — игра-демо для макета консоли: «космический тир»
//
// Плата:      ESP32-S3-DevKitC-1 N16R8, в Arduino IDE — «ESP32S3 Dev Module», PSRAM: OPI PSRAM
// Ядро:       esp32 by Espressif Systems 3.x
// Библиотека: LovyanGFX (by lovyan03). Карта microSD не нужна.
//
// Управление:
//   стик   — полёт (чем сильнее отклонён, тем быстрее)
//   A      — стрельба (держать — автоогонь)          IO17
//   B      — бомба: взрывает всех на экране (3 шт.)  IO18
//   START  — начать / пауза                          IO47
//   BOOT   — звук вкл/выкл                           IO0
//
// При включении стик не трогать: 0,5 с ищется его центр.
// Рекорд сохраняется во флеш-память и не пропадает после выключения.

#include <LovyanGFX.hpp>
#include <ESP_I2S.h>
#include <Preferences.h>

// ---------- Выводы (как на макете) ----------
constexpr int PIN_LCD_SCK  = 12;
constexpr int PIN_LCD_MOSI = 11;
constexpr int PIN_LCD_CS   = 10;
constexpr int PIN_LCD_DC   = 13;
constexpr int PIN_LCD_RST  = 14;
constexpr int PIN_LCD_BL   = 21;

constexpr int PIN_STICK_X  = 4;
constexpr int PIN_STICK_Y  = 5;

constexpr int PIN_BTN_A      = 17;
constexpr int PIN_BTN_B      = 18;
constexpr int PIN_BTN_START  = 47;
constexpr int PIN_BTN_SELECT = 0;   // кнопка BOOT на DevKitC

constexpr int PIN_I2S_BCLK = 9;
constexpr int PIN_I2S_LRC  = 6;
constexpr int PIN_I2S_DIN  = 7;
constexpr int PIN_AMP_SD   = 15;

// ---------- Что может понадобиться поменять ----------
constexpr bool     LCD_INVERT     = true;      // цвета в негативе — false
constexpr bool     LCD_BGR        = false;     // красный и синий перепутаны — true
constexpr uint8_t  LCD_ROTATION   = 1;         // вверх ногами — 3
constexpr uint32_t LCD_FREQ       = 40000000;  // можно попробовать 80000000
constexpr bool     STICK_SWAP_XY  = false;     // оси перепутаны — true
constexpr bool     STICK_INVERT_X = false;     // корабль летит не в ту сторону по X — true
constexpr bool     STICK_INVERT_Y = false;     // то же по Y
constexpr int      DEADZONE       = 15;        // мёртвая зона стика, %
constexpr uint32_t AUDIO_RATE     = 22050;
constexpr float    AUDIO_VOLUME   = 0.8f;      // 0…1

// ---------- Экран ----------
// Карты нет, поэтому экран один на шине SPI2 и на её «родных» выводах.
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 _panel;
  lgfx::Bus_SPI _bus;

 public:
  LGFX() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = LCD_FREQ;
      cfg.freq_read   = 16000000;
      cfg.spi_3wire   = false;
      cfg.use_lock    = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk    = PIN_LCD_SCK;
      cfg.pin_mosi    = PIN_LCD_MOSI;
      cfg.pin_miso    = -1;
      cfg.pin_dc      = PIN_LCD_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs           = PIN_LCD_CS;
      cfg.pin_rst          = PIN_LCD_RST;
      cfg.pin_busy         = -1;
      cfg.memory_width     = 240;
      cfg.memory_height    = 320;
      cfg.panel_width      = 240;
      cfg.panel_height     = 320;
      cfg.offset_x         = 0;
      cfg.offset_y         = 0;
      cfg.offset_rotation  = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable         = false;
      cfg.invert           = LCD_INVERT;
      cfg.rgb_order        = LCD_BGR;
      cfg.dlen_16bit       = false;
      cfg.bus_shared       = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};

LGFX lcd;
LGFX_Sprite canvas(&lcd);  // кадр рисуется целиком в памяти и отправляется на экран за раз

constexpr int SCREEN_W = 320;
constexpr int SCREEN_H = 240;

// Цвета (RGB565)
constexpr uint16_t C_BLACK  = 0x0000;
constexpr uint16_t C_WHITE  = 0xFFFF;
constexpr uint16_t C_GREY   = 0x7BEF;
constexpr uint16_t C_DGREY  = 0x39E7;
constexpr uint16_t C_RED    = 0xF800;
constexpr uint16_t C_GREEN  = 0x07E0;
constexpr uint16_t C_BLUE   = 0x001F;
constexpr uint16_t C_CYAN   = 0x07FF;
constexpr uint16_t C_YELLOW = 0xFFE0;
constexpr uint16_t C_ORANGE = 0xFD20;
constexpr uint16_t C_PURPLE = 0xA01F;
constexpr uint16_t C_PINK   = 0xFB56;

// Типы игровых объектов. Должны стоять до первой функции:
// Arduino IDE сама вставляет объявления функций перед первой из них.
struct Bullet { float x, y, vx, vy; bool alive; };
struct Enemy { float x, y, vx, vy, sway; int hp, type, flash, shootIn; bool alive; };
struct Particle { float x, y, vx, vy; uint8_t life, maxLife; uint16_t color; bool alive; };
struct Star { float x, y, speed; uint16_t color; };

// ---------- Стик (как в ConsoleTest) ----------
constexpr int   STICK_SAMPLES = 16;
constexpr float STICK_SMOOTH  = 0.35f;
constexpr float CENTER_TRACK  = 0.02f;

struct Axis {
  int pin;
  bool invert;
  float center = 2048;
  int minv = 0;
  int maxv = 4095;
  float filt = 2048;
};

Axis axX{STICK_SWAP_XY ? PIN_STICK_Y : PIN_STICK_X, STICK_INVERT_X};
Axis axY{STICK_SWAP_XY ? PIN_STICK_X : PIN_STICK_Y, STICK_INVERT_Y};

int readAvg(int pin, int n) {
  long sum = 0;
  for (int i = 0; i < n; i++) sum += analogRead(pin);
  return sum / n;
}

void calibrateCenter(Axis &a) {
  int c = readAvg(a.pin, 64);
  a.center = c;
  a.filt = c;
  a.minv = c - 300;  // края раздвигаются сами, пока стик водят до упора
  a.maxv = c + 300;
}

int readAxis(Axis &a) {
  int raw = readAvg(a.pin, STICK_SAMPLES);
  a.filt += (raw - a.filt) * STICK_SMOOTH;
  return (int)lroundf(a.filt);
}

int axisPercent(Axis &a, int raw) {
  if (raw < a.minv) a.minv = raw;
  if (raw > a.maxv) a.maxv = raw;
  float d = raw - a.center;
  float span = (d >= 0) ? (a.maxv - a.center) : (a.center - a.minv);
  if (span < 1) span = 1;
  float v = d * 100.0f / span;
  if (v > 100) v = 100;
  if (v < -100) v = -100;
  return (int)lroundf(a.invert ? -v : v);
}

// Читает стик: sx, sy от −100 до 100 (sy > 0 — вверх)
void readStick(int &sx, int &sy) {
  int rx = readAxis(axX);
  int ry = readAxis(axY);
  int px = axisPercent(axX, rx);
  int py = axisPercent(axY, ry);
  float m = sqrtf((float)px * px + (float)py * py);
  if (m < DEADZONE) {
    sx = 0;
    sy = 0;
    axX.center += (rx - axX.center) * CENTER_TRACK;
    axY.center += (ry - axY.center) * CENTER_TRACK;
    return;
  }
  float k = (m - DEADZONE) / (100.0f - DEADZONE) * 100.0f / m;
  sx = constrain((int)lroundf(px * k), -100, 100);
  sy = constrain((int)lroundf(py * k), -100, 100);
}

// ---------- Кнопки ----------
struct Btn {
  int pin;
  bool down = false;
  bool pressed = false;  // нажата именно в этом кадре
};
Btn btnA{PIN_BTN_A}, btnB{PIN_BTN_B}, btnStart{PIN_BTN_START}, btnSelect{PIN_BTN_SELECT};

void readButtons() {
  Btn *all[] = {&btnA, &btnB, &btnStart, &btnSelect};
  for (Btn *b : all) {
    bool d = digitalRead(b->pin) == LOW;
    b->pressed = d && !b->down;
    b->down = d;
  }
}

// ---------- Звук: до 4 эффектов одновременно ----------
enum : uint8_t { WAVE_SQUARE, WAVE_NOISE };

struct Voice {
  bool active = false;
  uint8_t wave = WAVE_SQUARE;
  float f0 = 0, f1 = 0;   // частота в начале и в конце, Гц
  float vol = 0;
  uint32_t len = 0, pos = 0;
  uint32_t phase = 0;
  uint16_t lfsr = 0xACE1;
  int8_t noise = 1;
  uint32_t gen = 0;       // меняется при каждом новом звуке в этом голосе
};

constexpr int VOICES = 4;
Voice voices[VOICES];
portMUX_TYPE audioMux = portMUX_INITIALIZER_UNLOCKED;
I2SClass i2s;
bool audioReady = false;
bool muted = false;

void sfx(uint8_t wave, float f0, float f1, uint16_t ms, float vol) {
  if (!audioReady || muted) return;
  portENTER_CRITICAL(&audioMux);
  int best = 0;
  uint32_t bestLeft = UINT32_MAX;
  for (int i = 0; i < VOICES; i++) {
    if (!voices[i].active) { best = i; break; }
    uint32_t left = voices[i].len - voices[i].pos;
    if (left < bestLeft) { bestLeft = left; best = i; }
  }
  Voice &v = voices[best];
  v.wave = wave;
  v.f0 = f0;
  v.f1 = f1;
  v.vol = vol;
  v.len = AUDIO_RATE * ms / 1000;
  v.pos = 0;
  v.phase = 0;
  v.gen++;
  v.active = true;
  portEXIT_CRITICAL(&audioMux);
}

void audioTask(void *) {
  const int N = 256;
  static int16_t buf[N * 2];
  Voice local[VOICES];
  for (;;) {
    portENTER_CRITICAL(&audioMux);
    memcpy(local, voices, sizeof local);
    portEXIT_CRITICAL(&audioMux);

    for (int i = 0; i < N; i++) {
      float mix = 0;
      for (int k = 0; k < VOICES; k++) {
        Voice &v = local[k];
        if (!v.active) continue;
        float t = (float)v.pos / v.len;
        float f = v.f0 + (v.f1 - v.f0) * t;
        float env = v.vol * (1.0f - t);
        uint32_t inc = (uint32_t)(f * (4294967296.0f / AUDIO_RATE));
        uint32_t prev = v.phase;
        v.phase += inc;
        float s;
        if (v.wave == WAVE_SQUARE) {
          s = (v.phase & 0x80000000u) ? -1.0f : 1.0f;
        } else {
          if (v.phase < prev) {  // новый случайный уровень с частотой f
            v.lfsr = (v.lfsr >> 1) ^ (uint16_t)(-(int16_t)(v.lfsr & 1u) & 0xB400u);
            v.noise = (v.lfsr & 1u) ? 1 : -1;
          }
          s = v.noise;
        }
        mix += s * env;
        if (++v.pos >= v.len) v.active = false;
      }
      float x = mix * 0.5f * AUDIO_VOLUME * 32767.0f;
      if (x > 32767.0f) x = 32767.0f;
      if (x < -32767.0f) x = -32767.0f;
      buf[2 * i] = buf[2 * i + 1] = (int16_t)x;
    }

    portENTER_CRITICAL(&audioMux);
    for (int k = 0; k < VOICES; k++) {
      if (voices[k].gen == local[k].gen) {  // за это время звук не перезапускали
        voices[k].pos = local[k].pos;
        voices[k].phase = local[k].phase;
        voices[k].lfsr = local[k].lfsr;
        voices[k].noise = local[k].noise;
        voices[k].active = local[k].active;
      }
    }
    portEXIT_CRITICAL(&audioMux);

    i2s.write((uint8_t *)buf, sizeof buf);
  }
}

void audioInit() {
  pinMode(PIN_AMP_SD, OUTPUT);
  digitalWrite(PIN_AMP_SD, HIGH);
  i2s.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DIN);
  if (!i2s.begin(I2S_MODE_STD, AUDIO_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("Audio: I2S init FAILED");
    return;
  }
  audioReady = true;
  xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 5, nullptr, 0);
}

// Звуки игры
void sndShot()      { sfx(WAVE_SQUARE, 1600, 700, 60, 0.25f); }
void sndHit()       { sfx(WAVE_SQUARE, 500, 250, 50, 0.35f); }
void sndBoom()      { sfx(WAVE_NOISE, 2500, 200, 300, 0.6f); }
void sndBigBoom()   { sfx(WAVE_NOISE, 4000, 80, 900, 1.0f); sfx(WAVE_SQUARE, 120, 40, 700, 0.5f); }
void sndPlayerHit() { sfx(WAVE_NOISE, 1500, 100, 600, 0.9f); sfx(WAVE_SQUARE, 300, 60, 500, 0.5f); }
void sndEnemyShot() { sfx(WAVE_SQUARE, 300, 500, 70, 0.15f); }
void sndLevelUp()   { sfx(WAVE_SQUARE, 600, 1500, 350, 0.35f); }
void sndBlip()      { sfx(WAVE_SQUARE, 900, 900, 40, 0.3f); }

void playNotes(const float *notes, int n, int ms) {
  for (int i = 0; i < n; i++) {
    sfx(WAVE_SQUARE, notes[i], notes[i], ms, 0.4f);
    delay(ms);
  }
}

// ---------- Игра ----------
enum State { ST_TITLE, ST_PLAY, ST_PAUSE, ST_OVER };
State state = ST_TITLE;

constexpr int MAX_SHOTS = 24, MAX_EBULLETS = 24, MAX_ENEMIES = 20, MAX_PARTS = 120, MAX_STARS = 70;
Bullet shots[MAX_SHOTS];
Bullet ebullets[MAX_EBULLETS];
Enemy enemies[MAX_ENEMIES];
Particle parts[MAX_PARTS];
Star stars[MAX_STARS];

struct Player {
  float x, y;
  int lives, bombs, invuln, cooldown;
} player;

uint32_t score = 0, hiScore = 0;
int level = 1;
int spawnIn = 0;
int flashFrames = 0;
int frameNo = 0;
char toast[32] = "";
int toastFrames = 0;
bool newHi = false;
float fps = 0;
Preferences prefs;

void showToast(const char *s, int frames) {
  strncpy(toast, s, sizeof toast - 1);
  toast[sizeof toast - 1] = 0;
  toastFrames = frames;
}

void initStars() {
  for (auto &s : stars) {
    s.x = random(SCREEN_W);
    s.y = random(SCREEN_H);
    int layer = random(3);
    s.speed = 0.5f + layer * 0.8f;
    s.color = layer == 0 ? C_DGREY : (layer == 1 ? C_GREY : C_WHITE);
  }
}

void explode(float x, float y, uint16_t color, int count) {
  for (int n = 0; n < count; n++) {
    for (auto &p : parts) {
      if (p.alive) continue;
      float a = random(0, 6283) / 1000.0f;
      float sp = random(5, 35) / 10.0f;
      p.x = x;
      p.y = y;
      p.vx = cosf(a) * sp;
      p.vy = sinf(a) * sp;
      p.maxLife = p.life = random(12, 30);
      p.color = (random(3) == 0) ? C_WHITE : color;
      p.alive = true;
      break;
    }
  }
}

void resetGame() {
  for (auto &b : shots) b.alive = false;
  for (auto &b : ebullets) b.alive = false;
  for (auto &e : enemies) e.alive = false;
  for (auto &p : parts) p.alive = false;
  player = {SCREEN_W / 2.0f, SCREEN_H - 40.0f, 3, 3, 60, 0};
  score = 0;
  level = 1;
  spawnIn = 30;
  newHi = false;
  showToast("LEVEL 1", 45);
}

void spawnEnemy() {
  for (auto &e : enemies) {
    if (e.alive) continue;
    int roll = random(100);
    if (level >= 3 && roll < 20) e.type = 2;        // камикадзе
    else if (level >= 2 && roll < 45) e.type = 1;   // крейсер
    else e.type = 0;                                // дрон
    e.x = random(20, SCREEN_W - 20);
    e.y = -15;
    e.sway = random(0, 6283) / 1000.0f;
    e.flash = 0;
    float speedUp = 1.0f + (level - 1) * 0.15f;
    if (e.type == 0) { e.hp = 1; e.vy = 1.2f * speedUp; e.vx = 0; }
    if (e.type == 1) { e.hp = 3; e.vy = 0.6f * speedUp; e.vx = 0; e.shootIn = random(30, 90); }
    if (e.type == 2) {
      e.hp = 1;
      e.vy = 2.6f * speedUp;
      e.vx = (player.x - e.x) / ((player.y - e.y) / e.vy);  // летит туда, где был игрок
      e.vx = constrain(e.vx, -2.5f, 2.5f);
    }
    e.alive = true;
    return;
  }
}

int enemyRadius(const Enemy &e) { return e.type == 1 ? 14 : 8; }
int enemyPoints(const Enemy &e) { return e.type == 1 ? 50 : (e.type == 2 ? 20 : 10); }
uint16_t enemyColor(const Enemy &e) { return e.type == 1 ? C_PURPLE : (e.type == 2 ? C_ORANGE : C_RED); }

void killEnemy(Enemy &e) {
  e.alive = false;
  score += enemyPoints(e);
  explode(e.x, e.y, enemyColor(e), e.type == 1 ? 30 : 16);
  sndBoom();
}

void hitPlayer() {
  if (player.invuln > 0) return;
  explode(player.x, player.y, C_CYAN, 40);
  sndPlayerHit();
  player.lives--;
  player.invuln = 90;
  flashFrames = 4;
  if (player.lives <= 0) {
    state = ST_OVER;
    if (score > hiScore) {
      hiScore = score;
      newHi = true;
      prefs.putUInt("hi", hiScore);
    }
    static const float over[] = {523, 392, 330, 262};
    playNotes(over, 4, 140);
  }
}

void useBomb() {
  if (player.bombs <= 0) return;
  player.bombs--;
  flashFrames = 6;
  sndBigBoom();
  for (auto &e : enemies) if (e.alive) killEnemy(e);
  for (auto &b : ebullets) b.alive = false;
}

bool near(float x1, float y1, float x2, float y2, float r) {
  float dx = x1 - x2, dy = y1 - y2;
  return dx * dx + dy * dy < r * r;
}

void updateStars(float speedK) {
  for (auto &s : stars) {
    s.y += s.speed * speedK;
    if (s.y >= SCREEN_H) {
      s.y -= SCREEN_H;
      s.x = random(SCREEN_W);
    }
  }
}

void updateParticles() {
  for (auto &p : parts) {
    if (!p.alive) continue;
    p.x += p.vx;
    p.y += p.vy;
    p.vx *= 0.96f;
    p.vy *= 0.96f;
    if (--p.life == 0) p.alive = false;
  }
}

void updatePlay(int sx, int sy) {
  // Игрок
  player.x += sx * 0.045f;
  player.y -= sy * 0.045f;
  player.x = constrain(player.x, 10.0f, SCREEN_W - 10.0f);
  player.y = constrain(player.y, 30.0f, SCREEN_H - 12.0f);
  if (player.invuln > 0) player.invuln--;
  if (player.cooldown > 0) player.cooldown--;

  if (btnA.down && player.cooldown == 0) {
    for (auto &b : shots) {
      if (b.alive) continue;
      b = {player.x, player.y - 10, 0, -9, true};
      break;
    }
    player.cooldown = 5;
    sndShot();
  }
  if (btnB.pressed) useBomb();

  // Пули игрока
  for (auto &b : shots) {
    if (!b.alive) continue;
    b.y += b.vy;
    if (b.y < -5) { b.alive = false; continue; }
    for (auto &e : enemies) {
      if (!e.alive || !near(b.x, b.y, e.x, e.y, enemyRadius(e) + 3)) continue;
      b.alive = false;
      e.flash = 3;
      if (--e.hp <= 0) killEnemy(e);
      else sndHit();
      break;
    }
  }

  // Враги
  if (--spawnIn <= 0) {
    spawnEnemy();
    spawnIn = max(10, 40 - level * 4) + random(0, 15);
  }
  for (auto &e : enemies) {
    if (!e.alive) continue;
    e.sway += 0.06f;
    e.y += e.vy;
    e.x += e.vx + (e.type == 0 ? sinf(e.sway) * 1.2f : 0);
    if (e.flash > 0) e.flash--;
    if (e.type == 1 && --e.shootIn <= 0 && e.y > 0 && e.y < SCREEN_H - 60) {
      for (auto &b : ebullets) {
        if (b.alive) continue;
        float dx = player.x - e.x;
        b = {e.x, e.y + 10, constrain(dx / 80.0f, -1.5f, 1.5f), 2.8f, true};
        break;
      }
      e.shootIn = random(50, 110) - level * 5;
      sndEnemyShot();
    }
    if (e.y > SCREEN_H + 20 || e.x < -30 || e.x > SCREEN_W + 30) { e.alive = false; continue; }
    if (near(e.x, e.y, player.x, player.y, enemyRadius(e) + 7)) {
      if (player.invuln == 0) {
        killEnemy(e);
        hitPlayer();
      }
    }
  }

  // Пули врагов
  for (auto &b : ebullets) {
    if (!b.alive) continue;
    b.x += b.vx;
    b.y += b.vy;
    if (b.y > SCREEN_H + 5) { b.alive = false; continue; }
    if (near(b.x, b.y, player.x, player.y, 8) && player.invuln == 0) {
      b.alive = false;
      hitPlayer();
    }
  }

  // Уровень растёт каждые 500 очков
  int newLevel = 1 + score / 500;
  if (newLevel > level) {
    level = newLevel;
    char s[24];
    snprintf(s, sizeof s, "LEVEL %d", level);
    showToast(s, 60);
    sndLevelUp();
    if (level % 3 == 0 && player.bombs < 5) player.bombs++;  // бонусная бомба
  }
}

// ---------- Рисование ----------
void drawShip(int x, int y, bool flame) {
  if (flame) canvas.fillTriangle(x - 4, y + 7, x + 4, y + 7, x, y + 10 + random(3, 9), C_ORANGE);
  canvas.fillTriangle(x, y - 10, x - 9, y + 8, x + 9, y + 8, C_CYAN);
  canvas.fillTriangle(x, y - 4, x - 3, y + 4, x + 3, y + 4, C_WHITE);
}

void drawEnemy(const Enemy &e) {
  int x = (int)e.x, y = (int)e.y;
  uint16_t c = e.flash ? C_WHITE : enemyColor(e);
  if (e.type == 0) {
    canvas.fillCircle(x, y, 8, c);
    canvas.fillCircle(x, y, 3, C_YELLOW);
  } else if (e.type == 1) {
    canvas.fillRoundRect(x - 14, y - 8, 28, 16, 4, c);
    canvas.fillRect(x - 3, y + 8, 6, 5, c);
    canvas.fillCircle(x - 6, y - 1, 2, C_YELLOW);
    canvas.fillCircle(x + 6, y - 1, 2, C_YELLOW);
    for (int i = 0; i < e.hp; i++) canvas.fillRect(x - 8 + i * 6, y - 13, 4, 2, C_GREEN);
  } else {
    canvas.fillTriangle(x, y + 10, x - 8, y - 8, x + 8, y - 8, c);
    canvas.fillCircle(x, y - 3, 2, C_WHITE);
  }
}

void drawStars() {
  for (auto &s : stars) canvas.drawPixel((int)s.x, (int)s.y, s.color);
}

void drawHud() {
  char s[32];
  canvas.setFont(&fonts::Font2);
  canvas.setTextDatum(textdatum_t::top_left);
  canvas.setTextColor(C_WHITE);
  snprintf(s, sizeof s, "%06u", (unsigned)score);
  canvas.drawString(s, 4, 2);
  canvas.setTextColor(C_GREY);
  snprintf(s, sizeof s, "HI %06u  L%d", (unsigned)hiScore, level);
  canvas.drawString(s, 70, 2);
  for (int i = 0; i < player.lives; i++) {
    int x = SCREEN_W - 10 - i * 14;
    canvas.fillTriangle(x, 4, x - 5, 14, x + 5, 14, C_CYAN);
  }
  for (int i = 0; i < player.bombs; i++) canvas.fillCircle(SCREEN_W - 10 - i * 10, 22, 3, C_ORANGE);
  if (muted) {
    canvas.setTextColor(C_RED);
    canvas.drawString("MUTE", 4, SCREEN_H - 16);
  }
  canvas.setTextColor(C_DGREY);
  snprintf(s, sizeof s, "%2.0f fps", fps);
  canvas.setTextDatum(textdatum_t::bottom_right);
  canvas.drawString(s, SCREEN_W - 2, SCREEN_H - 1);
  canvas.setTextDatum(textdatum_t::top_left);
}

void drawCentered(const char *s, int y, const lgfx::IFont *font, uint16_t color) {
  canvas.setFont(font);
  canvas.setTextDatum(textdatum_t::top_center);
  canvas.setTextColor(color);
  canvas.drawString(s, SCREEN_W / 2, y);
  canvas.setTextDatum(textdatum_t::top_left);
}

void render() {
  canvas.fillScreen(flashFrames > 0 ? C_WHITE : C_BLACK);
  if (flashFrames > 0) flashFrames--;
  drawStars();

  if (state == ST_TITLE) {
    drawCentered("SPACE DEMO", 50, &fonts::Font4, C_CYAN);
    drawCentered("ESP32-S3 console", 82, &fonts::Font2, C_GREY);
    drawCentered("Stick: fly   A: fire   B: bomb", 120, &fonts::Font2, C_WHITE);
    drawCentered("START: play / pause   BOOT: sound", 140, &fonts::Font2, C_WHITE);
    char s[32];
    snprintf(s, sizeof s, "HI-SCORE %06u", (unsigned)hiScore);
    drawCentered(s, 172, &fonts::Font2, C_YELLOW);
    if ((frameNo / 15) % 2 == 0) drawCentered("PRESS START", 200, &fonts::Font4, C_GREEN);
    drawShip(SCREEN_W / 2, 30, true);
  } else {
    for (auto &e : enemies) if (e.alive) drawEnemy(e);
    for (auto &b : shots) if (b.alive) canvas.fillRect((int)b.x - 1, (int)b.y - 4, 3, 8, C_YELLOW);
    for (auto &b : ebullets) if (b.alive) canvas.fillCircle((int)b.x, (int)b.y, 3, C_PINK);
    for (auto &p : parts) {
      if (!p.alive) continue;
      if (p.life > p.maxLife / 2) canvas.fillRect((int)p.x, (int)p.y, 2, 2, p.color);
      else canvas.drawPixel((int)p.x, (int)p.y, p.color);
    }
    bool blink = player.invuln > 0 && (frameNo / 3) % 2 == 0;
    if (state != ST_OVER && !blink) drawShip((int)player.x, (int)player.y, true);
    drawHud();

    if (toastFrames > 0) {
      drawCentered(toast, 100, &fonts::Font4, C_YELLOW);
      if (state == ST_PLAY) toastFrames--;
    }
    if (state == ST_PAUSE) drawCentered("PAUSE", 100, &fonts::Font4, C_WHITE);
    if (state == ST_OVER) {
      drawCentered("GAME OVER", 80, &fonts::Font4, C_RED);
      char s[32];
      snprintf(s, sizeof s, "SCORE %06u", (unsigned)score);
      drawCentered(s, 115, &fonts::Font2, C_WHITE);
      if (newHi) drawCentered("NEW HI-SCORE!", 138, &fonts::Font2, C_YELLOW);
      if ((frameNo / 15) % 2 == 0) drawCentered("START: again", 170, &fonts::Font2, C_GREEN);
    }
  }
  canvas.pushSprite(0, 0);
}

// ---------- Основное ----------
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Space demo ===");

  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, HIGH);
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_B, INPUT_PULLUP);
  pinMode(PIN_BTN_START, INPUT_PULLUP);
  pinMode(PIN_BTN_SELECT, INPUT_PULLUP);
  analogReadResolution(12);
  randomSeed(esp_random());

  lcd.init();
  lcd.setRotation(LCD_ROTATION);
  lcd.fillScreen(C_BLACK);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(C_WHITE);
  lcd.drawString("Don't touch the stick...", 10, 10);

  // Кадр 320×240 в PSRAM; если PSRAM выключена — 8-битный кадр во внутренней памяти
  canvas.setPsram(true);
  canvas.setColorDepth(16);
  if (!canvas.createSprite(SCREEN_W, SCREEN_H)) {
    Serial.println("16-bit frame in PSRAM failed, trying 8-bit");
    canvas.setPsram(false);
    canvas.setColorDepth(8);
    if (!canvas.createSprite(SCREEN_W, SCREEN_H)) {
      lcd.drawString("No memory for frame buffer!", 10, 30);
      lcd.drawString("Tools -> PSRAM: OPI PSRAM", 10, 50);
      while (true) delay(1000);
    }
  }

  prefs.begin("spacedemo", false);
  hiScore = prefs.getUInt("hi", 0);

  delay(400);
  calibrateCenter(axX);
  calibrateCenter(axY);
  Serial.printf("Stick center: X %d, Y %d\n", (int)axX.center, (int)axY.center);

  initStars();
  audioInit();
  static const float hello[] = {523, 659, 784, 1047};
  playNotes(hello, 4, 90);
}

void loop() {
  uint32_t t0 = millis();
  frameNo++;

  readButtons();
  int sx, sy;
  readStick(sx, sy);

  if (btnSelect.pressed) {
    muted = !muted;
    if (!muted) sndBlip();
    showToast(muted ? "SOUND OFF" : "SOUND ON", 30);
  }

  switch (state) {
    case ST_TITLE:
      updateStars(1.0f);
      if (btnStart.pressed || btnA.pressed) {
        resetGame();
        state = ST_PLAY;
        sndLevelUp();
      }
      break;
    case ST_PLAY:
      updateStars(1.0f + level * 0.2f);
      updatePlay(sx, sy);
      updateParticles();
      if (btnStart.pressed && state == ST_PLAY) {
        state = ST_PAUSE;
        sndBlip();
      }
      break;
    case ST_PAUSE:
      if (btnStart.pressed) {
        state = ST_PLAY;
        sndBlip();
      }
      break;
    case ST_OVER:
      updateStars(0.5f);
      updateParticles();
      if (btnStart.pressed) {
        resetGame();
        state = ST_PLAY;
        sndLevelUp();
      }
      break;
  }

  render();

  // ~30 кадров в секунду
  uint32_t dt = millis() - t0;
  if (dt < 33) delay(33 - dt);
  float inst = 1000.0f / (millis() - t0);
  fps = fps * 0.9f + inst * 0.1f;
}
