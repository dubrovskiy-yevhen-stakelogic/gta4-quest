// The welcome window and the GPU boost notice at run time (quest_welcome.h).
#include "quest_welcome.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <utility>

#include "quest_test_prop.h"
#include "quest_welcome_logic.h"

#if defined(__ANDROID__)
#include <android/log.h>
#include <sys/system_properties.h>
#define WLOG(...) __android_log_print(ANDROID_LOG_WARN, "GTA4XR", "welcome: " __VA_ARGS__)
#else
#define WLOG(...) ((void)0)
#endif

namespace quest_xr {
namespace welcome {
namespace {

namespace qw = quest_welcome;

constexpr int64_t kPollMs = 500;       // props, boost, capture request while anything waits or is up
constexpr int64_t kIdlePollMs = 2000;  // the test prop alone afterwards

std::atomic<bool> g_open{false}, g_wants{false};
std::atomic<int> g_why{qw::kNoFacts};
std::atomic<int64_t> g_facts_ms{0};

// XR thread only from here on.
qw::Machine g_machine;
std::string g_files;
int64_t g_next_poll = 0;
int g_boost = qw::kBoostUnknown, g_logged_why = -1, g_captures = 0;
uint64_t g_generation = 0;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::string Prop(const char* name) {
#if defined(__ANDROID__)
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 ? text : "";
#else
  (void)name;
  return {};
#endif
}
std::string ReadText(const std::string& path) {
  std::ifstream in(path);
  std::string line;
  std::getline(in, line);
  return line;
}

int ReadBoost() {
  const std::string fake = Prop("debug.gta4.vr_welcome_boost");
  if (fake.size() == 1 && fake[0] >= '0' && fake[0] <= '2') return fake[0] - '0';
  const std::string level = Prop("debug.oculus.gpuLevel"), beat = Prop("debug.gta4.boostd"),
                    request = ReadText(g_files + "/boost.txt");
  // A path that cannot be opened stays closed for the launch.
  static const char* const kFloor = "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq";
  static bool readable = true;
  int64_t floor_hz = 0;
  if (readable) {
    const std::string text = ReadText(kFloor);
    readable = !text.empty();
    floor_hz = qw::Number(text);
  }
  qw::BoostIn in;
  in.gpu_level = level;
  in.beat = beat;
  in.request = request;
  in.now_s = int64_t(std::time(nullptr));
  in.min_freq_hz = floor_hz;
  const int state = qw::BoostState(in);
  if (state != g_boost)
    WLOG("GPU boost %s (level '%s', helper '%s', floor %lld MHz, menu '%s')",
         state == qw::kBoostOn ? "on" : state == qw::kBoostMenuOff ? "off in the VR menu" : "OFF", level.c_str(),
         beat.c_str(), (long long)(floor_hz / 1000000), request.c_str());
  return state;
}

void Capture() {
  const std::string request = g_files + "/vr_welcome_capture_request";
  std::FILE* f = std::fopen(request.c_str(), "r");
  if (!f) return;
  std::fclose(f);
  std::remove(request.c_str());
  const qw::Text text = g_machine.state() == qw::kWindow ? qw::WindowText(g_boost) : qw::NoticeText();
  const quest_menu_logic::Image img = qw::Draw(text, 1600, 1400);
  const std::string base = g_files + "/vr_welcome_capture_" + std::to_string(++g_captures);
  const std::string ppm = quest_menu_logic::Ppm(img);
  std::ofstream(base + ".ppm", std::ios::binary).write(ppm.data(), std::streamsize(ppm.size()));
  std::ofstream lines(base + ".txt");
  for (const auto& line : qw::PlainText(text)) lines << line << "\n";
  WLOG("capture %s.ppm %ux%u", base.c_str(), img.width, img.height);
}

void Poll(int64_t now) {
  static quest_test_prop::EdgeProp ask;
  const std::string prop = Prop("debug.gta4.vr_welcome");
  std::string act;
  if (prop == "0") {
    if (g_machine.state() != qw::kDone) WLOG("off (debug.gta4.vr_welcome 0)");
    g_machine.Never();
  } else if (ask.Take(prop, &act) && (act == "1" || act == "2")) {
    WLOG("test: the %s at the next moment", act == "1" ? "window" : "notice");
    g_machine.Ask(act == "1" ? qw::kForceWindow : qw::kForceNotice);
    g_logged_why = -1;
  }
  if (g_machine.state() == qw::kDone) {
    g_next_poll = now + kIdlePollMs;
    return;
  }
  g_next_poll = now + kPollMs;
  const int boost = ReadBoost();
  if (boost != g_boost) {
    g_boost = boost;
    ++g_generation;
  }
  if (g_machine.state() != qw::kWait) {
    Capture();
  } else if (g_machine.why() != g_logged_why) {
    g_logged_why = g_machine.why();
    WLOG("waits: %s", qw::WhyName(g_logged_why));
  }
}

void Publish() {
  g_open.store(g_machine.state() == qw::kWindow, std::memory_order_relaxed);
  g_wants.store(g_machine.WantsMoment(), std::memory_order_relaxed);
}

}  // namespace

void Init(const std::string& files_dir) {
  if (!g_files.empty()) return;  // a new XR session in the same launch
  g_files = files_dir;
  g_machine.Start(false);  // in every launch: it also tells whether the GPU boost is on
  Publish();
  WLOG("version %s", quest_version::kVersion);
}

bool Pending() { return g_machine.state() != qw::kDone; }

void Frame(bool panel_free) {
  const int64_t now = NowMs();
  if (now >= g_next_poll) {
    Poll(now);
    Publish();
  }
  if (g_machine.state() == qw::kDone) return;
  qw::In in;
  in.now_ms = now;
  in.why = g_why.load(std::memory_order_relaxed);
  in.facts_ms = g_facts_ms.load(std::memory_order_acquire);
  in.panel_free = panel_free;
  in.boost = g_boost;
  if (!g_machine.Step(in)) return;
  ++g_generation;
  g_next_poll = now;
  Publish();
  [[maybe_unused]] const int state = g_machine.state();
  WLOG("%s (boost %s)", state == qw::kWindow ? "the window opens, the game stands still"
                        : state == qw::kNotice ? "the boost notice is up" : "nothing more to show in this launch",
       g_boost == qw::kBoostOn ? "on" : g_boost == qw::kBoostMenuOff ? "off in the VR menu" : "off");
}

bool TakesPad(bool a) {
  if (!Open()) return false;
  if (g_machine.Press(a, NowMs())) {
    Publish();
    WLOG("closed with A, the game goes on");
  }
  return true;  // the closing press too: the menu's carry keeps it from the game until it is released
}

std::vector<std::string> Lines(uint64_t* generation) {
  if (generation) *generation = 1ull << 62 | g_generation;  // apart from the VR menu's own, in the same overlay
  return qw::Encode(true, g_boost);
}
bool Rasterize(const std::vector<std::string>& lines, uint32_t max_width, uint32_t max_height, menu::Pixels* out) {
  if (!qw::IsWelcomeLines(lines)) return false;
  quest_menu_logic::Image img = qw::RasterizeLines(lines, max_width, max_height);
  out->width = img.width;
  out->height = img.height;
  out->rgba = std::move(img.rgba);
  return true;
}
bool NoticeUp() { return g_machine.state() == qw::kNotice; }
std::vector<std::string> NoticeLines(uint64_t* generation) {
  if (generation) *generation = 1;
  return qw::Encode(false, qw::kBoostOff);
}

bool Open() { return g_open.load(std::memory_order_relaxed); }
bool WantsMoment() { return g_wants.load(std::memory_order_relaxed); }
void SetMoment(const qw::Moment& moment) {
  g_why.store(qw::WhyNot(moment), std::memory_order_relaxed);
  g_facts_ms.store(NowMs(), std::memory_order_release);
}

}  // namespace welcome
}  // namespace quest_xr
