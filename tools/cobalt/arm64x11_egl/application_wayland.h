
#ifndef STARBOARD_LINUX_ARM64X11_EGL_APPLICATION_WAYLAND_H_
#define STARBOARD_LINUX_ARM64X11_EGL_APPLICATION_WAYLAND_H_

#include <wayland-client.h>
#include <wayland-egl.h>
#include <xkbcommon/xkbcommon.h>

struct wp_viewporter;
struct wp_viewport;

#include <deque>
#include <memory>

#include "starboard/common/mutex.h"
#include "starboard/configuration.h"
#include "starboard/event.h"
#include "starboard/input.h"
#include "starboard/key.h"
#include "starboard/shared/internal_only.h"
#include "starboard/shared/starboard/application.h"
#include "starboard/shared/starboard/queue_application.h"
#include "starboard/window.h"

struct xdg_wm_base;
struct xdg_surface;
struct xdg_toplevel;

struct SbWindowPrivate {
  wl_surface* surface = nullptr;
  xdg_surface* xdg_surf = nullptr;
  xdg_toplevel* toplevel = nullptr;
  wl_egl_window* egl_window = nullptr;
  int width = 1280;
  int height = 720;
  bool configured = false;
};

namespace starboard {
namespace shared {
namespace wayland {

class ApplicationWayland : public shared::starboard::QueueApplication {
 public:
  explicit ApplicationWayland(SbEventHandleCallback callback);
  ~ApplicationWayland() override;

  static ApplicationWayland* Get() {
    return static_cast<ApplicationWayland*>(
        shared::starboard::Application::Get());
  }

  wl_display* wl_dpy() const { return display_; }

  SbWindow CreateWindow(const SbWindowOptions* options);
  bool DestroyWindow(SbWindow window);
  SbWindow GetFirstWindow() const { return window_; }

  // Wayland callback helpers
  void OnRegistryGlobal(wl_registry* reg, uint32_t name,
                        const char* iface, uint32_t version);
  void OnSeatCapabilities(uint32_t caps);
  void OnKeymap(uint32_t format, int fd, uint32_t size);
  void OnKey(uint32_t key, uint32_t state);
  void OnModifiers(uint32_t depressed, uint32_t latched,
                   uint32_t locked, uint32_t group);
  void OnToplevelClose();
  void OnToplevelConfigure(int32_t w, int32_t h);
  void OnRepeatInfo(int32_t rate, int32_t delay);
  void OnKeyboardLeave();

 protected:
  void Initialize() override;
  void Teardown() override;
  bool MayHaveSystemEvents() override;
  Event* PollNextSystemEvent() override;
  Event* WaitForSystemEventWithTimeout(int64_t time) override;
  void WakeSystemEventWait() override;

 private:
  void EnqueueKeyEvent(SbInputEventType type, SbKey key, uint32_t modifiers);
  int64_t ServiceKeyRepeat();

  wl_display* display_ = nullptr;
  wl_registry* registry_ = nullptr;
  wl_compositor* compositor_ = nullptr;
  xdg_wm_base* wm_base_ = nullptr;
  wl_seat* seat_ = nullptr;
  wl_keyboard* keyboard_ = nullptr;
  wp_viewporter* viewporter_ = nullptr;
  wp_viewport* viewport_ = nullptr;
  int32_t output_w_ = 0;
  int32_t output_h_ = 0;

  void ApplyViewport();

  xkb_context* xkb_ctx_ = nullptr;
  xkb_keymap* xkb_keymap_ = nullptr;
  xkb_state* xkb_state_ = nullptr;

  SbWindow window_ = kSbWindowInvalid;

  // Client-side key repeat; labwc's defaults until repeat_info arrives.
  int32_t repeat_rate_ = 25;
  int32_t repeat_delay_ms_ = 600;
  uint32_t repeat_code_ = 0;  // evdev code of the held key, 0 = none
  SbKey repeat_key_ = kSbKeyUnknown;
  uint32_t repeat_mods_ = 0;
  int64_t repeat_next_us_ = 0;
  int wake_fd_ = -1;

  Mutex pending_mutex_;
  std::deque<Event*> pending_events_;
};

}  // namespace wayland
}  // namespace shared
}  // namespace starboard

#endif  // STARBOARD_LINUX_ARM64X11_EGL_APPLICATION_WAYLAND_H_
