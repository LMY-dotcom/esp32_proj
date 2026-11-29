// 目标：ESP32-S3（N16R8）+ MAX98357A 网络音乐播放（实验任务 ①-1）
//   1. 连 Wi-Fi（nuaawifi-2.4g，开放网络）
//   2. 从 HTTP(S) 下载 MP3，经 I2S 输出到 MAX98357A 播放
//   3. 一首放完自动播下一首，列表循环
//
// 接线（与实验图 2 一致）：
//   ESP32-S3 GPIO15 -> MAX98357A BCLK
//   ESP32-S3 GPIO16 -> MAX98357A LRC (WS)
//   ESP32-S3 GPIO7  -> MAX98357A DIN
//   ESP32-S3 5V     -> MAX98357A Vin（同时把 SD 脚短接到 Vin）
//   ESP32-S3 GND    -> MAX98357A GND（同时把 GAIN 脚短接到 GND）
//   MAX98357A +/-   -> 喇叭
// INMP441 麦克风（GPIO4/5/6）属于后续录音任务，这里不初始化。
//
// 任务划分（关键）：
//   呼吸灯跑在独立任务里，音频拉流/解码跑在另一个任务里。
//   音频库的 info() 事件是「入队」后由 audio.loop() 派发的，一旦 connecttohost()
//   阻塞在 setup() 里，loop() 永不执行，串口日志和呼吸灯会一起停摆。
#include <Arduino.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include <cstring>

#include "Audio.h"

// ---------------- 用户可改配置 ----------------
// 校园网 nuaawifi-2.4g 是 Portal 网页认证（华为 ME60），板子拿不到数据只会收到登录页，
// 所以板子走 PC 的移动热点，由 PC 提供出口与本地音频服务。
constexpr const char* kWifiSsid = "esp32-link";      // PC 移动热点
constexpr const char* kWifiPass = "esp32test123";    // 热点密码

constexpr int kPinBclk = 15;  // -> MAX98357A BCLK
constexpr int kPinLrc = 16;   // -> MAX98357A LRC / WS
constexpr int kPinDout = 7;   // -> MAX98357A DIN

constexpr uint8_t kVolume = 18;  // 库默认 21 级（0-21）

#ifndef PIN_RGB
#define PIN_RGB 48  // 板载 WS2812；部分 v1.1 板为 38，可用 -DPIN_RGB=38 覆盖
#endif

// 首选：PC 上起的静态 HTTP 服务（纯 HTTP，不涉及 TLS，支持 Range 与 EOF）。
// 见 README「运行方式」；mp3 放在仓库 audio/ 目录，用 scripts/serve-audio.ps1 启动。
constexpr const char* kPlaylist[] = {
    "http://192.168.137.1:8000/song1.mp3",
    "http://192.168.137.1:8000/song2.mp3",
    "http://192.168.137.1:8000/song3.mp3",
};
// 备选：公网纯 HTTP 的 MP3 直播流（Icecast，80 端口，不涉及 TLS）。
// 直播流无固定长度，且服务端常用 Connection: close，长时间播放会周期性重连。
constexpr const char* kFallbackPlaylist[] = {
    "http://icecast.omroep.nl/radio4-bb-mp3",  // 古典音乐
    "http://icecast.omroep.nl/radio2-bb-mp3",  // 流行
    "http://icecast.omroep.nl/3fm-bb-mp3",     // 流行/摇滚
};
constexpr size_t kPlaylistLen = sizeof(kPlaylist) / sizeof(kPlaylist[0]);
constexpr size_t kFallbackLen = sizeof(kFallbackPlaylist) / sizeof(kFallbackPlaylist[0]);
// ---------------- 配置结束 ----------------

namespace {

Audio audio;

enum class LedState { Booting, WifiConnecting, Ready, Playing, Error };
volatile LedState g_led = LedState::Booting;

size_t g_trackIndex = 0;
volatile bool g_eofPending = false;  // evt_eof 置位，由音频任务切下一首
bool g_streaming = false;            // 当前是否已成功拉流

// 本地 HTTP 服务是首选音源。只有在它整轮都不可用时才退到公网直播流，
// 并且回退期间仍会定期回头重试本地，一旦 PC 端服务起来就切回去。
constexpr uint32_t kLocalRetryMs = 30000;  // 回退期间重试本地服务的间隔
bool g_usingFallback = false;              // 当前是否在用公网直播流
uint32_t g_lastLocalTry = 0;               // 上次尝试本地服务的时刻
size_t g_localFailStreak = 0;              // 本地服务连续失败曲目数（用于日志诊断）

// 库在自己的上下文里调用本回调，所以只打印/置标志，不做耗时操作
void onAudioInfo(Audio::msg_t m) {
  switch (m.e) {
    case Audio::evt_eof:
      g_eofPending = true;
      break;
    case Audio::evt_info:
    case Audio::evt_bitrate:
    case Audio::evt_streamtitle:
    case Audio::evt_name:
    case Audio::evt_lasthost:
      Serial.printf("[audio] %s\n", m.msg ? m.msg : "");
      break;
    case Audio::evt_log:
      // 库里 LOGI 信息量太大，只保留错误与警告
      if (m.s && (strcmp(m.s, "LOGE") == 0 || strcmp(m.s, "LOGW") == 0)) {
        Serial.printf("[lib %s] %s\n", m.s, m.msg ? m.msg : "");
      }
      break;
    default:
      break;
  }
}

// 呼吸灯：三角波亮度包络 + gamma 校正，颜色随状态变化。
// 跑在独立任务里，网络阻塞时也能继续呼吸。
void updateLed() {
  constexpr uint32_t kBreathMs = 3000;  // 一次完整呼吸
  constexpr uint8_t kMaxBright = 64;    // 上限，避免刺眼/过流

  uint8_t r = 0, g = 0, b = 0;
  switch (g_led) {
    case LedState::Booting:        break;                  // 灭
    case LedState::WifiConnecting: b = 1;          break;  // 蓝
    case LedState::Ready:          g = 1;          break;  // 绿
    case LedState::Playing:        g = 1; b = 1;   break;  // 青
    case LedState::Error:          r = 1;          break;  // 红
  }

  const uint32_t phase = millis() % kBreathMs;
  const uint32_t half = kBreathMs / 2;
  const uint8_t lvl = static_cast<uint8_t>(
      (phase < half ? phase : kBreathMs - phase) * kMaxBright / half);
  const uint8_t v = static_cast<uint8_t>(lvl * lvl / kMaxBright);  // gamma 校正，低亮更柔和

  rgbLedWrite(PIN_RGB, r ? v : 0, g ? v : 0, b ? v : 0);
}

void ledTask(void*) {
  for (;;) {
    updateLed();
    vTaskDelay(pdMS_TO_TICKS(20));  // 50 Hz，呼吸足够顺滑
  }
}

// 从 "https://host[:port]/path" 里拆出 host 与端口
void splitUrl(const char* url, char* host, size_t hostLen, uint16_t& port, bool& ssl) {
  const char* p = url;
  ssl = strncmp(p, "https://", 8) == 0;
  if (ssl) {
    p += 8;
  } else if (strncmp(p, "http://", 7) == 0) {
    p += 7;
  }
  port = ssl ? 443 : 80;

  size_t i = 0;
  while (*p && *p != '/' && *p != ':' && i + 1 < hostLen) host[i++] = *p++;
  host[i] = '\0';
  if (*p == ':') port = static_cast<uint16_t>(atoi(p + 1));
}

// 拉流前的网络自检：DNS -> TCP -> (TLS)，失败时能明确指出卡在哪一步
bool netPrecheck(const char* url) {
  char host[128];
  uint16_t port = 0;
  bool ssl = false;
  splitUrl(url, host, sizeof(host), port, ssl);

  Serial.printf("[net] DNS 解析 %s ...\n", host);
  IPAddress ip;
  uint32_t t0 = millis();
  if (!WiFi.hostByName(host, ip)) {
    Serial.printf("[net] DNS 失败（%lu ms），当前 DNS=%s\n",
                  static_cast<unsigned long>(millis() - t0),
                  WiFi.dnsIP().toString().c_str());
    return false;
  }
  Serial.printf("[net] %s -> %s（%lu ms）\n", host, ip.toString().c_str(),
                static_cast<unsigned long>(millis() - t0));

  Serial.printf("[net] TCP %s:%u ...\n", ip.toString().c_str(), port);
  NetworkClient probe;
  probe.setConnectionTimeout(5000);
  t0 = millis();
  const int fd = probe.connect(ip, port, 5000);
  const uint32_t dt = millis() - t0;
  probe.stop();
  if (fd <= 0) {
    Serial.printf("[net] TCP 失败 fd=%d（%lu ms），端口 %u 不通/被拦截\n", fd,
                  static_cast<unsigned long>(dt), port);
    return false;
  }
  Serial.printf("[net] TCP 成功（%lu ms）\n", static_cast<unsigned long>(dt));

  if (!ssl) return true;

  // TLS 握手单独试一次：学校网络常有 SNI/证书拦截，卡在这一步时 connecttohost
  // 会长时间无输出，先把结论打出来
  Serial.printf("[net] TLS 握手 %s:443 ...\n", host);
  NetworkClientSecure tls;
  tls.setInsecure();  // 只验证连通性，不校验证书
  tls.setHandshakeTimeout(12);
  t0 = millis();
  const int tsock = tls.connect(host, 443, 12000);
  const uint32_t tlsDt = millis() - t0;
  tls.stop();
  if (tsock <= 0) {
    Serial.printf("[net] TLS 失败（%lu ms），HTTPS 站被拦截，需换 HTTP 源\n",
                  static_cast<unsigned long>(tlsDt));
    return false;
  }
  Serial.printf("[net] TLS 成功（%lu ms）\n", static_cast<unsigned long>(tlsDt));
  return true;
}

// 轻量探测：本地 HTTP 服务是否已就绪。只做一次 TCP 连接，不打断当前播放。
bool probeLocal() {
  char host[128];
  uint16_t port = 0;
  bool ssl = false;
  splitUrl(kPlaylist[0], host, sizeof(host), port, ssl);

  IPAddress ip;
  if (!WiFi.hostByName(host, ip)) return false;

  NetworkClient probe;
  probe.setConnectionTimeout(1500);
  const int fd = probe.connect(ip, port, 1500);
  probe.stop();
  return fd > 0;
}

// 尝试播放一个 URL；返回是否成功建立流
bool tryPlay(const char* url) {
  Serial.printf("[play] %s\n", url);
  if (!netPrecheck(url)) {
    g_led = LedState::Error;
    return false;
  }

  g_led = LedState::Playing;
  Serial.println("[play] connecttohost 开始");
  const bool ok = audio.connecttohost(url);
  Serial.printf("[play] connecttohost -> %s\n", ok ? "OK" : "FAILED");
  if (!ok) g_led = LedState::Error;
  return ok;
}

// 开始播放指定曲目。本地 HTTP 服务为严格首选：
//   本地可用 -> 播本地文件，绝不退到公网；
//   本地整轮不可用 -> 退到公网直播流，并每 kLocalRetryMs 回头重试本地。
bool startTrack(size_t idx) {
  g_trackIndex = idx % kPlaylistLen;
  g_eofPending = false;
  Serial.printf("[play] %u/%u\n", static_cast<unsigned>(g_trackIndex + 1),
                static_cast<unsigned>(kPlaylistLen));

  // 回退状态下，只有到了重试时刻才回头试本地，避免每首都先卡一次预检
  const bool retryLocalNow =
      !g_usingFallback || (millis() - g_lastLocalTry >= kLocalRetryMs);

  if (retryLocalNow) {
    g_lastLocalTry = millis();
    if (tryPlay(kPlaylist[g_trackIndex])) {
      if (g_usingFallback) {
        Serial.println("[play] 本地 HTTP 服务已恢复，切回本地音源");
      }
      g_usingFallback = false;
      g_localFailStreak = 0;
      return true;
    }
    ++g_localFailStreak;
    Serial.printf("[play] 本地 HTTP 服务不可用（连续 %u 首），改用公网直播流\n",
                  static_cast<unsigned>(g_localFailStreak));
    g_usingFallback = true;
  }

  if (tryPlay(kFallbackPlaylist[g_trackIndex % kFallbackLen])) return true;

  // 回退也失败：把状态复位，让下一轮重新走「本地优先」的完整判断
  g_usingFallback = false;
  g_lastLocalTry = 0;
  return false;
}

void audioTask(void*) {
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    if (!g_streaming) {
      if (startTrack(g_trackIndex)) {
        g_streaming = true;
      } else {
        g_trackIndex = (g_trackIndex + 1) % kPlaylistLen;
        vTaskDelay(pdMS_TO_TICKS(5000));  // 失败后停 5 s 再试下一首
      }
      continue;
    }

    // 回退期间主动探测本地服务：一旦 PC 端起来，立刻切回首选音源
    if (g_usingFallback && millis() - g_lastLocalTry >= kLocalRetryMs) {
      g_lastLocalTry = millis();
      if (probeLocal()) {
        Serial.println("[play] 检测到本地 HTTP 服务已就绪，切回本地");
        audio.stopSong();
        g_streaming = false;
        g_usingFallback = false;
        g_localFailStreak = 0;
        g_eofPending = false;  // stopSong() 可能触发 evt_eof，别让它当作正常切歌
        continue;
      }
    }

    audio.loop();  // 派发 info 事件、推进 HTTP/播放列表状态机

    if (g_eofPending) {
      g_eofPending = false;
      g_streaming = false;
      g_trackIndex = (g_trackIndex + 1) % kPlaylistLen;
      Serial.println("[play] 本曲结束，切下一首");
      continue;
    }

    vTaskDelay(pdMS_TO_TICKS(1));  // 让出 CPU，避免看门狗复位
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1500);  // 等串口监视器挂上

  Serial.println();
  Serial.println("=== MAX98357A 网络音乐播放（实验 ①-1）===");
  Serial.printf("chip %s rev %d, flash %lu MB, psram %lu MB\n", ESP.getChipModel(),
                ESP.getChipRevision(),
                static_cast<unsigned long>(ESP.getFlashChipSize() / (1024 * 1024)),
                static_cast<unsigned long>(ESP.getPsramSize() / (1024 * 1024)));

  rgbLedWrite(PIN_RGB, 0, 0, 0);

  // 呼吸灯任务先起来：与音频解耦，任何阻塞都不会让它停
  xTaskCreateUniversal(ledTask, "ledTask", 4096, nullptr, 1, nullptr, ARDUINO_RUNNING_CORE);

  if (ESP.getPsramSize() == 0) {
    // setPinout() 内部强制 psramInit()，没有 PSRAM 会直接失败
    Serial.println("[fatal] 未检测到 PSRAM，音频库无法工作，请检查 platformio.ini 板型");
    g_led = LedState::Error;
    return;
  }

  Audio::audio_info_callback = onAudioInfo;

  // setPinout(BCLK, LRC, DOUT)
  if (!audio.setPinout(kPinBclk, kPinLrc, kPinDout)) {
    Serial.println("[fatal] I2S 初始化失败，检查 GPIO15/16/7 接线与 PSRAM");
    g_led = LedState::Error;
    return;
  }
  Serial.printf("[i2s] BCLK=%d LRC=%d DOUT=%d\n", kPinBclk, kPinLrc, kPinDout);

  audio.setVolume(kVolume);
  Serial.printf("[i2s] 音量 %u/%u\n", audio.getVolume(), audio.getVolumeSteps());

  // 别用默认的长等待，网络不通时尽快暴露问题
  audio.setConnectionTimeout(6000, 12000);

  g_led = LedState::WifiConnecting;
  Serial.printf("[wifi] 连接 %s ...\n", kWifiSsid);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // 关省电，保证持续下载不断流
  WiFi.begin(kWifiSsid, kWifiPass);

  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(200);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[wifi] 连接失败");
    g_led = LedState::Error;
    return;
  }
  Serial.printf("[wifi] 已连接 IP=%s GW=%s DNS=%s RSSI=%d dBm\n",
                WiFi.localIP().toString().c_str(), WiFi.gatewayIP().toString().c_str(),
                WiFi.dnsIP().toString().c_str(), WiFi.RSSI());
  g_led = LedState::Ready;

  // 音频任务：预检 + 拉流 + 解码推进全在这里，阻塞也不影响呼吸灯
  xTaskCreateUniversal(audioTask, "audioTask", 24 * 1024, nullptr, 2, nullptr,
                       ARDUINO_RUNNING_CORE);
}

void loop() {
  // 播放状态遥测，便于无示波器时判断是否真的在解码
  static uint32_t lastStatus = 0;
  const uint32_t now = millis();
  if (now - lastStatus >= 3000) {
    lastStatus = now;
    Serial.printf("[stat] src=%s track=%u/%u running=%d sr=%u bps=%u ch=%u vol=%u heap=%u\n",
                  g_usingFallback ? "fallback" : "local",
                  static_cast<unsigned>(g_trackIndex + 1),
                  static_cast<unsigned>(kPlaylistLen), audio.isRunning() ? 1 : 0,
                  audio.getSampleRate(), audio.getBitsPerSample(), audio.getChannels(),
                  audio.getVolume(), ESP.getFreeHeap());
  }

  // 播放过程中掉线就重连
  static uint32_t lastWifiCheck = 0;
  static bool wifiWasDown = false;
  if (now - lastWifiCheck >= 5000) {
    lastWifiCheck = now;
    if (WiFi.status() != WL_CONNECTED) {
      if (!wifiWasDown) {
        wifiWasDown = true;
        Serial.println("[wifi] 掉线，重新连接");
        g_led = LedState::WifiConnecting;
        WiFi.reconnect();
      }
    } else if (wifiWasDown) {
      wifiWasDown = false;
      Serial.println("[wifi] 已恢复");
      if (g_led == LedState::WifiConnecting) g_led = LedState::Ready;
    }
  }

  delay(50);
}