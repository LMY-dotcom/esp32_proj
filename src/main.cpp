// 目标：ESP32-S3（N16R8）最小验板工程
//   1. 串口输出 "hello nuaa..."
//   2. 用板上 WS2812 做呼吸灯
//
// 全程使用 millis() 做非阻塞调度，不用 delay() 驱动动画，
// 便于后续在同一 loop() 里追加 WiFi / 音频等任务。
#include <Arduino.h>

// 板上 WS2812 数据引脚。大多数 N16R8 板为 GPIO48；
// 若点灯无反应，用 build_flags 里的 -DPIN_RGB=38 覆盖（或直接在此改 38）。
#ifndef PIN_RGB
#define PIN_RGB 48
#endif

namespace {

// 呼吸灯颜色（默认红色）。想换颜色只改这三个值即可：
//   暖白 255,180,120 ／ 青色 0,180,255 ／ 绿色 0,255,0
constexpr uint8_t kLedR = 255, kLedG = 0, kLedB = 0;

constexpr uint8_t kMaxBrightness = 64;      // 0-255。WS2812 很亮，64 已是舒适亮度
constexpr uint32_t kBreathMs = 3000;        // 一次完整「渐亮 -> 渐灭」的周期
constexpr uint32_t kFrameMs = 20;           // 刷新步进；3000/20 = 150 级，足够平滑
constexpr uint32_t kHelloMs = 2000;         // "hello nuaa..." 心跳打印周期

// 开机自检：一眼确认 Flash / PSRAM 是否与 N16R8 相符（配错板型会在这里暴露）
void printIdentityCard() {
  Serial.printf("chip  %s rev %d, %d cores @ %lu MHz\n", ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getChipCores(), static_cast<unsigned long>(ESP.getCpuFreqMHz()));
  Serial.printf("flash %lu MB (expect 16), psram %lu MB (expect 8), heap %lu KB\n",
                static_cast<unsigned long>(ESP.getFlashChipSize() / (1024 * 1024)),
                static_cast<unsigned long>(ESP.getPsramSize() / (1024 * 1024)),
                static_cast<unsigned long>(ESP.getFreeHeap() / 1024));
  Serial.printf("rgb   GPIO %d, breath %lu ms\n", PIN_RGB, static_cast<unsigned long>(kBreathMs));

  if (ESP.getPsramSize() == 0) {
    Serial.println("warn  no PSRAM detected - check the board setting in platformio.ini");
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1500);  // 等串口监视器挂上，避免丢掉第一行

  Serial.println("hello nuaa...");
  printIdentityCard();

  rgbLedWrite(PIN_RGB, 0, 0, 0);  // 显式熄灭，确立已知初始状态
}

void loop() {
  static uint32_t lastHello = 0;
  static uint32_t lastFrame = 0;
  const uint32_t now = millis();

  if (now - lastHello >= kHelloMs) {
    lastHello = now;
    Serial.println("hello nuaa...");
  }

  if (now - lastFrame >= kFrameMs) {
    lastFrame = now;

    // 三角波：0 -> 峰值 -> 0，周期 kBreathMs
    const uint32_t half = (kBreathMs / kFrameMs) / 2;
    const uint32_t t = (now % kBreathMs) / kFrameMs;
    const uint32_t raw = t < half ? t : (2 * half - 1 - t);

    // 先归一到 0..kMaxBrightness，再取平方做 gamma 校正，呼吸更接近人眼感受
    const uint8_t lvl = static_cast<uint8_t>(raw * kMaxBrightness / (half - 1));

    // 注意除数是 kMaxBrightness 而不是 255：
    // 255 会把峰值压到 kMaxBrightness²/255 ≈ 16（即 16/255），亮度损失过半且只有 17 级；
    // 除以 kMaxBrightness 可让峰值真正达到 kMaxBrightness（64/255），且有 49 级过渡。
    const uint8_t g = static_cast<uint8_t>(static_cast<uint32_t>(lvl) * lvl / kMaxBrightness);

    rgbLedWrite(PIN_RGB, kLedR * g / 255, kLedG * g / 255, kLedB * g / 255);
  }

  delay(1);  // 让出 CPU，避免任务看门狗复位
}
