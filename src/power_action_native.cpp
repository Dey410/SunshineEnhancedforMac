#include "power_action.h"

#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

namespace nvhttp::power_action {

  bool native_sleep_supported() {
    const io_connect_t port = IOPMFindPowerManagement(kIOMainPortDefault);
    if (port == IO_OBJECT_NULL) {
      return false;
    }
    IOServiceClose(port);
    return true;
  }

  bool native_sleep() {
    const io_connect_t port = IOPMFindPowerManagement(kIOMainPortDefault);
    if (port == IO_OBJECT_NULL) {
      return false;
    }
    const IOReturn status = IOPMSleepSystem(port);
    IOServiceClose(port);
    return status == kIOReturnSuccess;
  }
}  // namespace nvhttp::power_action
