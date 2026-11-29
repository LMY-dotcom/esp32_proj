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
#include <esp_wifi.h>
#include <esp_wifi_ap_get_sta_list.h>

// ---------------- 用户可改配置 ----------------
// 音源默认是 PC 上的本地 HTTP 服务，所以 PC 与板子必须处于同一网段。两种组网方式：
//   A. PC 开移动热点（192.168.137.1），板子连 esp32-link；
//   B. PC 与板子都连同一个校园网 SSID，板子用 PC 的校园网 IP（见 LOCAL_AUDIO_HOST）。
// 本机 Intel AX201 驱动无法启动 SoftAP（Hosted network: No + Netwtw12 5010），
// 校园网又在 AP 侧开了客户端隔离（板子与 PC 互不可达），所以默认改成：
//   C. 板子自己开 SoftAP（esp32-audio），PC 连到这个热点上当音频服务器。
//      AP 与它自己的客户端处在同一 BSS，不受客户端隔离限制，也不依赖外网。
// AP_MODE=0 可退回「板子连外部 SSID」的 B 方案，例如手机热点：
//   -DAP_MODE=0 -DWIFI_SSID='"esp32-link"' -DWIFI_PASS='"esp32test123"'
//   -DLOCAL_AUDIO_HOST='"192.168.137.1"'
#ifndef AP_MODE
#define AP_MODE 1
#endif
#ifndef AP_SSID
#define AP_SSID "esp32-audio"
#endif
#ifndef AP_PASS
#define AP_PASS "esp32audio"  // WPA2 要求至少 8 位
#endif
#ifndef WIFI_SSID
#define WIFI_SSID "nuaawifi-2.4g"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif
constexpr const char* kApSsid = AP_SSID;
constexpr const char* kApPass = AP_PASS;
constexpr const char* kWifiSsid = WIFI_SSID;
constexpr const char* kWifiPass = WIFI_PASS;

constexpr int kPinBclk = 15;  // -> MAX98357A BCLK
constexpr int kPinLrc = 16;   // -> MAX98357A LRC / WS
constexpr int kPinDout = 7;   // -> MAX98357A DIN

constexpr uint8_t kVolume = 18;  // 库默认 21 级（0-21）

#ifndef PIN_RGB
#define PIN_RGB 48  // 板载 WS2812；部分 v1.1 板为 38，可用 -DPIN_RGB=38 覆盖
#endif

// 首选：PC 上起的静态 HTTP 服务（纯 HTTP，不涉及 TLS，支持 Range 与 EOF）。
// 见 README「运行方式」；mp3 放在仓库 audio/ 目录，用 scripts/serve-audio.ps1 启动。
// AP 模式下 PC 的地址由板子的 DHCP 动态分配，所以这里只给初值：
// 启动后会扫描已连接站点，用 8000 端口能连上的那个替换（见 discoverAudioHost）。
// 非 AP 模式（AP_MODE=0）用 -DLOCAL_AUDIO_HOST='"x.x.x.x"' 指定即可。
#ifndef LOCAL_AUDIO_HOST
#define LOCAL_AUDIO_HOST "192.168.4.2"  // AP 模式下板子固定为 192.168.4.1
#endif
#ifndef LOCAL_AUDIO_PORT
#define LOCAL_AUDIO_PORT 8000
#endif
constexpr uint16_t kLocalAudioPort = LOCAL_AUDIO_PORT;
constexpr size_t kPlaylistLen = 3;
constexpr size_t kUrlLen = 96;
constexpr const char* kTrackPaths[kPlaylistLen] = {"/song1.mp3", "/song2.mp3", "/song3.mp3"};

char g_audioHost[16] = LOCAL_AUDIO_HOST;      // 运行时确定的音频服务器地址
char g_playlist[kPlaylistLen][kUrlLen];       // 由 g_audioHost 生成，见 rebuildPlaylist()

// 备选：公网纯 HTTP 的 MP3 直播流（Icecast，80 端口，不涉及 TLS）。
// 直播流无固定长度，且服务端常用 Connection: close，长时间播放会周期性重连。
// AP 模式下板子通常没有外网出口，这组仅作为兜底。
constexpr const char* kFallbackPlaylist[] = {
    "http://icecast.omroep.nl/radio4-bb-mp3",  // 古典音乐
    "http://icecast.omroep.nl/radio2-bb-mp3",  // 流行
    "http://icecast.omroep.nl/3fm-bb-mp3",     // 流行/摇滚
};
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

// 用当前 g_audioHost 重新拼出整条播放列表
void rebuildPlaylist() {
  for (size_t i = 0; i < kPlaylistLen; ++i) {
    snprintf(g_playlist[i], kUrlLen, "http://%s:%u%s", g_audioHost,
             static_cast<unsigned>(kLocalAudioPort), kTrackPaths[i]);
  }
}

// AP 模式下没有 STA 连接，WiFi.status() 永远是 WL_NO_SSID_AVAIL，
// 所以「网络就绪」要按模式分开判断。
bool netReady() {
#if AP_MODE
  return WiFi.getMode() == WIFI_MODE_AP || WiFi.getMode() == WIFI_MODE_APSTA;
#else
  return WiFi.status() == WL_CONNECTED;
#endif
}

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
  splitUrl(g_playlist[0], host, sizeof(host), port, ssl);

  IPAddress ip;
  if (!WiFi.hostByName(host, ip)) return false;

  NetworkClient probe;
  probe.setConnectionTimeout(1500);
  const int fd = probe.connect(ip, port, 1500);
  probe.stop();
  return fd > 0;
}

#if AP_MODE
  // AP 模式下 PC 的 IP 由 DHCP 动态分配，但板子知道每个已连接站点的地址，
  // 直接拿站点 IP 去试 8000 端口，连得通的就是音频服务器。
  // 这样不用在固件里写死 PC 地址，换机器/换路由器都不必重新烧录。
  bool discoverAudioHost(uint32_t perTryMs = 800) {
    wifi_sta_list_t staList;
    if (esp_wifi_ap_get_sta_list(&staList) != ESP_OK || staList.num == 0) {
      Serial.println("[ap] 尚无客户端连接");
      return false;
    }
    wifi_sta_mac_ip_list_t ipList;
    if (esp_wifi_ap_get_sta_list_with_ip(&staList, &ipList) != ESP_OK || ipList.num == 0) {
      Serial.println("[ap] 取不到客户端 IP（等待 DHCP/ARP）");
      return false;
    }

    for (int i = 0; i < ipList.num; ++i) {
      const IPAddress ip(ipList.sta[i].ip.addr);
      NetworkClient probe;
      probe.setConnectionTimeout(perTryMs);
      const int fd = probe.connect(ip, kLocalAudioPort, perTryMs);
      probe.stop();
      Serial.printf("[ap] 探测 %s:%u -> %s\n", ip.toString().c_str(),
                    static_cast<unsigned>(kLocalAudioPort), fd > 0 ? "OK" : "FAIL");
      if (fd > 0) {
        snprintf(g_audioHost, sizeof(g_audioHost), "%s", ip.toString().c_str());
        rebuildPlaylist();
        return true;
    }
  }
    return false;
  }
#else
  bool discoverAudioHost(uint32_t = 0) {
    return probeLocal();
  }
#endif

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
    if (tryPlay(g_playlist[g_trackIndex])) {
      if (g_usingFallback) {
        Serial.println("[play] 本地 HTTP 服务已恢复，切回本地音源");
      }
      g_usingFallback = false;
      g_localFailStreak = 0;
      return true;
    }
    ++g_localFailStreak;
        Serial.printf("[play] 本地 HTTP 服务不可用（连续 %u 首）\n",
                  static_cast<unsigned>(g_localFailStreak));
#if AP_MODE
        // AP 模式下板子没有外网出口，公网流只会白白拖长超时，直接交给上层重试
        return false;
#endif
    g_usingFallback = true;
  }

#if !AP_MODE
  if (tryPlay(kFallbackPlaylist[g_trackIndex % kFallbackLen])) return true;

  // 回退也失败：把状态复位，让下一轮重新走「本地优先」的完整判断
  g_usingFallback = false;
  g_lastLocalTry = 0;
#endif
  return false;
}

void audioTask(void*) {
  for (;;) {
    if (!netReady()) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    if (!g_streaming) {
#if AP_MODE
          // AP 模式下 PC 的地址由 DHCP 分配，每次起播前重新确认音频服务器。
          // 找不到就等待（不退到公网，AP 模式没有外网出口）。
          if (!discoverAudioHost()) {
            Serial.println("[src] 未发现音频服务器，等待 PC 连入热点并在 8000 端口起服务");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
          }
#endif
      if (startTrack(g_trackIndex)) {
        g_streaming = true;
      } else {
        g_trackIndex = (g_trackIndex + 1) % kPlaylistLen;
        vTaskDelay(pdMS_TO_TICKS(5000));  // 失败后停 5 s 再试下一首
      }
      continue;
    }

#if !AP_MODE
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
#endif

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
#if AP_MODE
    // 板子自己当 AP：PC 连上来后直接同处 192.168.4.0/24，不存在客户端隔离
    Serial.printf("[ap] 启动热点 SSID=%s PASS=%s\n", kApSsid, kApPass);
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    if (!WiFi.softAP(kApSsid, kApPass)) {
      Serial.println("[fatal] SoftAP 启动失败");
      g_led = LedState::Error;
      return;
    }
    Serial.printf("[ap] 就绪 IP=%s 掩码=%s\n", WiFi.softAPIP().toString().c_str(),
                  WiFi.softAPSubnetMask().toString().c_str());
    Serial.printf("[ap] 请让 PC 连接 Wi-Fi「%s」，密码「%s」\n", kApSsid, kApPass);
    g_led = LedState::Ready;
#else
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
#endif

    // 打印音源端点：AP 模式下 PC 的地址由 DHCP 分配，这里先试一次自动发现
    rebuildPlaylist();
    Serial.printf("[src] 本地优先 %s\n", g_playlist[0]);
    if (discoverAudioHost()) {
      Serial.printf("[src] 已选音频服务器 http://%s:%u\n", g_audioHost,
                    static_cast<unsigned>(kLocalAudioPort));
      Serial.printf("[src] 播放列表 %s\n", g_playlist[0]);
    } else {
      Serial.printf("[src] 暂未发现音频服务器，音频任务将持续重试\n");
  }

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
    Serial.printf("[stat] src=%s track=%u/%u running=%d sr=%lu bps=%u ch=%u vol=%u heap=%lu\n",
                  g_usingFallback ? "fallback" : "local",
                  static_cast<unsigned>(g_trackIndex + 1),
                  static_cast<unsigned>(kPlaylistLen), audio.isRunning() ? 1 : 0,
                                    static_cast<unsigned long>(audio.getSampleRate()),
                                    static_cast<unsigned>(audio.getBitsPerSample()),
                                    static_cast<unsigned>(audio.getChannels()),
                                    static_cast<unsigned>(audio.getVolume()),
                                    static_cast<unsigned long>(ESP.getFreeHeap()));
  }

  // AP 模式下没有 STA 可重连，只报告客户端数量，保证状态可观测
#if AP_MODE
    static uint32_t lastApCheck = 0;
    static uint8_t lastStaNum = 0xFF;
    if (now - lastApCheck >= 5000) {
      lastApCheck = now;
      const uint8_t n = WiFi.softAPgetStationNum();
      if (n != lastStaNum) {
        lastStaNum = n;
        Serial.printf("[ap] 已连接客户端 %u 个\n", static_cast<unsigned>(n));
        if (n > 0 && g_led == LedState::WifiConnecting) g_led = LedState::Ready;
    }
    }
#else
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
#endif

  delay(50);
}
