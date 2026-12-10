
#include "starboard/event.h"
#include "starboard/linux/arm64x11_egl/application_wayland.h"
#include "starboard/shared/starboard/link_receiver.h"

int SbRunStarboardMain(int argc, char** argv, SbEventHandleCallback callback) {
  starboard::shared::wayland::ApplicationWayland application(callback);
  int result = 0;
  {
    starboard::shared::starboard::LinkReceiver receiver(&application);
    result = application.Run(argc, argv);
  }
  return result;
}
