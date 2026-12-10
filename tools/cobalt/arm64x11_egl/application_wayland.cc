
#include "starboard/linux/arm64x11_egl/application_wayland.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <time.h>

#include <cstring>

#include "starboard/common/log.h"
#include "starboard/linux/arm64x11_egl/viewporter-client-protocol.h"
#include "starboard/linux/arm64x11_egl/xdg-shell-client-protocol.h"
#include "starboard/player.h"
#include "starboard/shared/linux/system_network_status.h"
#include "starboard/shared/starboard/audio_sink/audio_sink_internal.h"

namespace starboard {
namespace shared {
namespace wayland {

namespace {

SbKey XkbSymToSbKey(xkb_keysym_t sym) {
  switch (sym) {
    case XKB_KEY_Left: return kSbKeyLeft;
    case XKB_KEY_Right: return kSbKeyRight;
    case XKB_KEY_Up: return kSbKeyUp;
    case XKB_KEY_Down: return kSbKeyDown;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
    case XKB_KEY_Select: return kSbKeyReturn;
    case XKB_KEY_Escape:
    case XKB_KEY_XF86Back: return kSbKeyEscape;
    case XKB_KEY_BackSpace: return kSbKeyBack;
    case XKB_KEY_Tab: return kSbKeyTab;
    case XKB_KEY_space: return kSbKeySpace;
    case XKB_KEY_Delete: return kSbKeyDelete;
    case XKB_KEY_Home: return kSbKeyHome;
    case XKB_KEY_End: return kSbKeyEnd;
    case XKB_KEY_Page_Up: return kSbKeyPrior;
    case XKB_KEY_Page_Down: return kSbKeyNext;
    case XKB_KEY_XF86AudioPlay:
    case XKB_KEY_XF86AudioPause: return kSbKeyMediaPlayPause;
    case XKB_KEY_XF86AudioStop: return kSbKeyMediaStop;
    case XKB_KEY_XF86AudioNext: return kSbKeyMediaNextTrack;
    case XKB_KEY_XF86AudioPrev: return kSbKeyMediaPrevTrack;
    case XKB_KEY_XF86AudioRewind: return kSbKeyMediaRewind;
    case XKB_KEY_XF86AudioForward: return kSbKeyMediaFastForward;
    case XKB_KEY_XF86Search: return kSbKeyBrowserSearch;
    case XKB_KEY_minus: return kSbKeyOemMinus;
    case XKB_KEY_equal: return kSbKeyOemPlus;
    case XKB_KEY_period: return kSbKeyOemPeriod;
    case XKB_KEY_comma: return kSbKeyOemComma;
    case XKB_KEY_slash: return kSbKeyOem2;
    default:
      break;
  }
  if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) {
    return static_cast<SbKey>(kSbKey0 + (sym - XKB_KEY_0));
  }
  if (sym >= XKB_KEY_a && sym <= XKB_KEY_z) {
    return static_cast<SbKey>(kSbKeyA + (sym - XKB_KEY_a));
  }
  if (sym >= XKB_KEY_A && sym <= XKB_KEY_Z) {
    return static_cast<SbKey>(kSbKeyA + (sym - XKB_KEY_A));
  }
  return kSbKeyUnknown;
}

void WmBasePing(void*, xdg_wm_base* wm, uint32_t serial) {
  xdg_wm_base_pong(wm, serial);
}
const xdg_wm_base_listener kWmBaseListener = {WmBasePing};

void XdgSurfaceConfigure(void* data, xdg_surface* surf, uint32_t serial) {
  auto* win = static_cast<SbWindowPrivate*>(data);
  xdg_surface_ack_configure(surf, serial);
  win->configured = true;
}
const xdg_surface_listener kXdgSurfaceListener = {XdgSurfaceConfigure};

void ToplevelConfigure(void* data, xdg_toplevel*, int32_t w, int32_t h,
                       wl_array*) {
  static_cast<ApplicationWayland*>(data)->OnToplevelConfigure(w, h);
}
void ToplevelClose(void* data, xdg_toplevel*) {
  static_cast<ApplicationWayland*>(data)->OnToplevelClose();
}
const xdg_toplevel_listener kToplevelListener = {
    ToplevelConfigure, ToplevelClose, nullptr, nullptr};

void KbKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd,
              uint32_t size) {
  static_cast<ApplicationWayland*>(data)->OnKeymap(format, fd, size);
}
void KbEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
void KbLeave(void* data, wl_keyboard*, uint32_t, wl_surface*) {
  static_cast<ApplicationWayland*>(data)->OnKeyboardLeave();
}
void KbKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key,
           uint32_t state) {
  static_cast<ApplicationWayland*>(data)->OnKey(key, state);
}
void KbModifiers(void* data, wl_keyboard*, uint32_t, uint32_t depressed,
                 uint32_t latched, uint32_t locked, uint32_t group) {
  static_cast<ApplicationWayland*>(data)->OnModifiers(depressed, latched,
                                                      locked, group);
}
void KbRepeatInfo(void* data, wl_keyboard*, int32_t rate, int32_t delay) {
  static_cast<ApplicationWayland*>(data)->OnRepeatInfo(rate, delay);
}

int64_t MonotonicUs() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}
const wl_keyboard_listener kKbListener = {
    KbKeymap, KbEnter, KbLeave, KbKey, KbModifiers, KbRepeatInfo};

void SeatCaps(void* data, wl_seat*, uint32_t caps) {
  static_cast<ApplicationWayland*>(data)->OnSeatCapabilities(caps);
}
void SeatName(void*, wl_seat*, const char*) {}
const wl_seat_listener kSeatListener = {SeatCaps, SeatName};

void RegGlobal(void* data, wl_registry* reg, uint32_t name,
               const char* iface, uint32_t version) {
  static_cast<ApplicationWayland*>(data)->OnRegistryGlobal(reg, name, iface,
                                                           version);
}
void RegRemove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener kRegListener = {RegGlobal, RegRemove};

}  // namespace

ApplicationWayland::ApplicationWayland(SbEventHandleCallback callback)
    : QueueApplication(callback) {
  SbAudioSinkPrivate::Initialize();
  NetworkNotifier::GetOrCreateInstance();
  Initialize();
}

ApplicationWayland::~ApplicationWayland() {
  Teardown();
  SbAudioSinkPrivate::TearDown();
}

void ApplicationWayland::Initialize() {
  if (display_) return;
  wake_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  xkb_ctx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  display_ = wl_display_connect(nullptr);
  if (!display_) {
    SB_LOG(ERROR) << "Wayland: wl_display_connect() failed";
    return;
  }
  registry_ = wl_display_get_registry(display_);
  wl_registry_add_listener(registry_, &kRegListener, this);
  wl_display_roundtrip(display_);
  wl_display_roundtrip(display_);
  SB_LOG(INFO) << "Wayland: initialized (compositor=" << (compositor_ != nullptr)
               << " wm_base=" << (wm_base_ != nullptr)
               << " seat=" << (seat_ != nullptr) << ")";
}

void ApplicationWayland::Teardown() {
  if (window_ != kSbWindowInvalid) {
    DestroyWindow(window_);
  }
  if (keyboard_) { wl_keyboard_destroy(keyboard_); keyboard_ = nullptr; }
  if (seat_) { wl_seat_destroy(seat_); seat_ = nullptr; }
  if (viewporter_) { wp_viewporter_destroy(viewporter_); viewporter_ = nullptr; }
  if (wm_base_) { xdg_wm_base_destroy(wm_base_); wm_base_ = nullptr; }
  if (compositor_) { wl_compositor_destroy(compositor_); compositor_ = nullptr; }
  if (registry_) { wl_registry_destroy(registry_); registry_ = nullptr; }
  if (display_) { wl_display_disconnect(display_); display_ = nullptr; }
  if (xkb_state_) { xkb_state_unref(xkb_state_); xkb_state_ = nullptr; }
  if (xkb_keymap_) { xkb_keymap_unref(xkb_keymap_); xkb_keymap_ = nullptr; }
  if (xkb_ctx_) { xkb_context_unref(xkb_ctx_); xkb_ctx_ = nullptr; }
  if (wake_fd_ >= 0) { close(wake_fd_); wake_fd_ = -1; }
}

void ApplicationWayland::OnRegistryGlobal(wl_registry* reg, uint32_t name,
                                          const char* iface, uint32_t version) {
  if (strcmp(iface, wl_compositor_interface.name) == 0) {
    compositor_ = static_cast<wl_compositor*>(
        wl_registry_bind(reg, name, &wl_compositor_interface, 4));
  } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
    wm_base_ = static_cast<xdg_wm_base*>(
        wl_registry_bind(reg, name, &xdg_wm_base_interface, 1));
    xdg_wm_base_add_listener(wm_base_, &kWmBaseListener, this);
  } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
    viewporter_ = static_cast<wp_viewporter*>(
        wl_registry_bind(reg, name, &wp_viewporter_interface, 1));
  } else if (strcmp(iface, wl_seat_interface.name) == 0) {
    uint32_t v = version >= 5 ? 5 : version;
    seat_ = static_cast<wl_seat*>(
        wl_registry_bind(reg, name, &wl_seat_interface, v));
    wl_seat_add_listener(seat_, &kSeatListener, this);
  }
}

void ApplicationWayland::OnSeatCapabilities(uint32_t caps) {
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard_) {
    keyboard_ = wl_seat_get_keyboard(seat_);
    wl_keyboard_add_listener(keyboard_, &kKbListener, this);
  }
}

void ApplicationWayland::OnKeymap(uint32_t format, int fd, uint32_t size) {
  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
    close(fd);
    return;
  }
  char* map = static_cast<char*>(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0));
  close(fd);
  if (map == MAP_FAILED) return;
  if (xkb_state_) xkb_state_unref(xkb_state_);
  if (xkb_keymap_) xkb_keymap_unref(xkb_keymap_);
  xkb_keymap_ = xkb_keymap_new_from_string(
      xkb_ctx_, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
  munmap(map, size);
  if (xkb_keymap_) {
    xkb_state_ = xkb_state_new(xkb_keymap_);
  }
}

void ApplicationWayland::OnModifiers(uint32_t depressed, uint32_t latched,
                                     uint32_t locked, uint32_t group) {
  if (xkb_state_) {
    xkb_state_update_mask(xkb_state_, depressed, latched, locked, 0, 0, group);
  }
}

void ApplicationWayland::OnKey(uint32_t key, uint32_t state) {
  if (!xkb_state_ || window_ == kSbWindowInvalid) return;
  xkb_keycode_t kc = key + 8;
  xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_state_, kc);
  SbKey sb_key = XkbSymToSbKey(sym);
  if (sb_key == kSbKeyUnknown) return;

  uint32_t mods = 0;
  if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_SHIFT,
                                   XKB_STATE_MODS_EFFECTIVE) > 0) {
    mods |= kSbKeyModifiersShift;
  }
  if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_CTRL,
                                   XKB_STATE_MODS_EFFECTIVE) > 0) {
    mods |= kSbKeyModifiersCtrl;
  }
  bool pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
  EnqueueKeyEvent(pressed ? kSbInputEventTypePress : kSbInputEventTypeUnpress,
                  sb_key, mods);

  // Wayland leaves key repeat to the client (wl_keyboard.repeat_info): a held
  // remote key (seeking, scrolling a row) repeats like on X11.
  if (pressed) {
    if (repeat_rate_ > 0 && xkb_keymap_key_repeats(xkb_keymap_, kc)) {
      repeat_code_ = key;
      repeat_key_ = sb_key;
      repeat_mods_ = mods;
      repeat_next_us_ = MonotonicUs() + int64_t{repeat_delay_ms_} * 1000;
    } else {
      repeat_code_ = 0;
    }
  } else if (key == repeat_code_) {
    repeat_code_ = 0;
  }
}

void ApplicationWayland::OnRepeatInfo(int32_t rate, int32_t delay) {
  repeat_rate_ = rate > 0 ? rate : 0;
  repeat_delay_ms_ = delay > 0 ? delay : 0;
  if (repeat_rate_ == 0) repeat_code_ = 0;
}

void ApplicationWayland::OnKeyboardLeave() {
  repeat_code_ = 0;
}

// Queues the repeats that are due; returns microseconds to the next one, or -1.
int64_t ApplicationWayland::ServiceKeyRepeat() {
  if (repeat_code_ == 0 || window_ == kSbWindowInvalid) return -1;
  int64_t now = MonotonicUs();
  int64_t interval = 1000000 / repeat_rate_;
  if (now >= repeat_next_us_) {
    EnqueueKeyEvent(kSbInputEventTypePress, repeat_key_, repeat_mods_);
    // One repeat per wake-up: a stalled frame must not unload a burst of seeks.
    repeat_next_us_ = now + interval;
  }
  return repeat_next_us_ - now;
}

void ApplicationWayland::EnqueueKeyEvent(SbInputEventType type, SbKey key,
                                         uint32_t modifiers) {
  auto* data = new SbInputData();
  memset(data, 0, sizeof(*data));
  data->window = window_;
  data->type = type;
  data->device_type = kSbInputDeviceTypeRemote;
  data->device_id = 1;
  data->key = key;
  data->key_location = kSbKeyLocationUnspecified;
  data->key_modifiers = modifiers;
  auto* ev = new Event(kSbEventTypeInput, data,
                       &shared::starboard::Application::DeleteDestructor<SbInputData>);
  ScopedLock lock(pending_mutex_);
  pending_events_.push_back(ev);
}

void ApplicationWayland::OnToplevelClose() {
  Stop(0);
}

void ApplicationWayland::OnToplevelConfigure(int32_t w, int32_t h) {
  // Cobalt keeps rendering into its fixed (e.g. 1280x720) EGL buffer; the
  // compositor scales that buffer to the fullscreen size via wp_viewport.
  if (w > 0 && h > 0) {
    output_w_ = w;
    output_h_ = h;
    ApplyViewport();
  }
}

void ApplicationWayland::ApplyViewport() {
  if (!viewport_ || output_w_ <= 0 || output_h_ <= 0) return;
  wp_viewport_set_destination(viewport_, output_w_, output_h_);
}

SbWindow ApplicationWayland::CreateWindow(const SbWindowOptions* options) {
  if (!display_ || !compositor_ || !wm_base_) {
    SB_LOG(ERROR) << "Wayland: CreateWindow before Wayland globals ready";
    return kSbWindowInvalid;
  }
  auto* win = new SbWindowPrivate();
  win->width = (options && options->size.width > 0) ? options->size.width : 1280;
  win->height = (options && options->size.height > 0) ? options->size.height : 720;

  win->surface = wl_compositor_create_surface(compositor_);
  win->xdg_surf = xdg_wm_base_get_xdg_surface(wm_base_, win->surface);
  xdg_surface_add_listener(win->xdg_surf, &kXdgSurfaceListener, win);
  win->toplevel = xdg_surface_get_toplevel(win->xdg_surf);
  xdg_toplevel_add_listener(win->toplevel, &kToplevelListener, this);
  xdg_toplevel_set_app_id(win->toplevel, "org.tvwebapp.youtube_tv");
  xdg_toplevel_set_title(win->toplevel, "YouTube TV");
  if (viewporter_) {
    viewport_ = wp_viewporter_get_viewport(viewporter_, win->surface);
  }
  xdg_toplevel_set_fullscreen(win->toplevel, nullptr);
  wl_surface_commit(win->surface);

  for (int i = 0; i < 50 && !win->configured; ++i) {
    wl_display_roundtrip(display_);
  }

  win->egl_window = wl_egl_window_create(win->surface, win->width, win->height);
  ApplyViewport();
  window_ = win;
  SB_LOG(INFO) << "Wayland: created fullscreen wl_egl_window " << win->width
               << "x" << win->height << " scaled to " << output_w_ << "x"
               << output_h_ << (viewport_ ? " (wp_viewport)" : " (no viewporter)") << " app_id=org.tvwebapp.youtube_tv";
  return win;
}

bool ApplicationWayland::DestroyWindow(SbWindow window) {
  if (!window || window == kSbWindowInvalid) return false;
  if (window->egl_window) wl_egl_window_destroy(window->egl_window);
  if (viewport_) { wp_viewport_destroy(viewport_); viewport_ = nullptr; }
  if (window->toplevel) xdg_toplevel_destroy(window->toplevel);
  if (window->xdg_surf) xdg_surface_destroy(window->xdg_surf);
  if (window->surface) wl_surface_destroy(window->surface);
  if (window_ == window) window_ = kSbWindowInvalid;
  delete window;
  return true;
}

bool ApplicationWayland::MayHaveSystemEvents() {
  return display_ != nullptr;
}

shared::starboard::Application::Event* ApplicationWayland::PollNextSystemEvent() {
  return WaitForSystemEventWithTimeout(0);
}

shared::starboard::Application::Event* ApplicationWayland::WaitForSystemEventWithTimeout(
    int64_t time_us) {
  {
    ScopedLock lock(pending_mutex_);
    if (!pending_events_.empty()) {
      Event* ev = pending_events_.front();
      pending_events_.pop_front();
      return ev;
    }
  }
  if (!display_) return nullptr;

  while (wl_display_prepare_read(display_) != 0) {
    wl_display_dispatch_pending(display_);
  }
  wl_display_flush(display_);

  struct pollfd fds[2];
  fds[0].fd = wl_display_get_fd(display_);
  fds[0].events = POLLIN;
  fds[0].revents = 0;
  fds[1].fd = wake_fd_;
  fds[1].events = POLLIN;
  fds[1].revents = 0;

  int timeout_ms = 0;
  if (time_us > 0) {
    int64_t ms = (time_us + 999) / 1000;
    timeout_ms = ms > 1000 ? 1000 : static_cast<int>(ms);
  }
  int64_t repeat_us = ServiceKeyRepeat();
  if (repeat_us >= 0) {
    int repeat_ms = static_cast<int>((repeat_us + 999) / 1000);
    if (repeat_ms < timeout_ms) timeout_ms = repeat_ms;
  }
  int rc = poll(fds, wake_fd_ >= 0 ? 2 : 1, timeout_ms);
  if (rc > 0 && (fds[0].revents & POLLIN)) {
    wl_display_read_events(display_);
    wl_display_dispatch_pending(display_);
  } else {
    wl_display_cancel_read(display_);
  }
  if (rc > 0 && wake_fd_ >= 0 && (fds[1].revents & POLLIN)) {
    uint64_t v = 0;
    ssize_t ignored = read(wake_fd_, &v, sizeof(v));
    (void)ignored;
  }
  ServiceKeyRepeat();

  ScopedLock lock(pending_mutex_);
  if (!pending_events_.empty()) {
    Event* ev = pending_events_.front();
    pending_events_.pop_front();
    return ev;
  }
  return nullptr;
}

void ApplicationWayland::WakeSystemEventWait() {
  if (wake_fd_ >= 0) {
    uint64_t one = 1;
    ssize_t ignored = write(wake_fd_, &one, sizeof(one));
    (void)ignored;
  }
}

}  // namespace wayland
}  // namespace shared
}  // namespace starboard

// Starboard C Window & Player bounds APIs
extern "C" {

SbWindow SbWindowCreate(const SbWindowOptions* options) {
  return starboard::shared::wayland::ApplicationWayland::Get()->CreateWindow(
      options);
}

bool SbWindowDestroy(SbWindow window) {
  return starboard::shared::wayland::ApplicationWayland::Get()->DestroyWindow(
      window);
}

void* SbWindowGetPlatformHandle(SbWindow window) {
  if (!SbWindowIsValid(window)) return nullptr;
  return window->egl_window;
}

bool SbWindowGetSize(SbWindow window, SbWindowSize* size) {
  if (!SbWindowIsValid(window) || !size) return false;
  size->width = window->width;
  size->height = window->height;
  size->video_pixel_ratio = 1.0f;
  return true;
}

void SbPlayerSetBounds(SbPlayer player, int z_index, int x, int y,
                       int width, int height) {
  (void)player; (void)z_index; (void)x; (void)y; (void)width; (void)height;
}

}  // extern "C"
