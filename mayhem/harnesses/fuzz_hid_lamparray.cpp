// HID LampArray devices (usage page 0x59): HIDLampArrayController parses the device's HID report
// descriptor and its LampArrayAttributes / LampAttributes feature reports, and
// RGBController_HIDLampArray builds zones/LEDs from them and sends colour updates
// (DeviceUpdateLEDs, cf. upstream fix 4a4f04825c "bad lamp count"). All of that data comes from the
// USB device, which is untrusted (a malicious or broken peripheral).
//
// The device is simulated by the hidapi mock in fake_hidapi.h, served from the fuzz input:
//   input[0..1]   little-endian report-descriptor length (capped at the hidapi maximum)
//   next bytes    the report descriptor
//   rest          a stream consumed by successive hid_get_feature_report() calls (zeros once
//                 exhausted); writes and set-reports succeed.
// Construction mirrors DetectHIDLampArrayControllers: the RGBController is only created when the
// controller reports a lamp count, then every LED-update entry point is driven once.
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <hidapi.h>
#include "fuzz_common.h"
#include "HIDLampArrayController.h"
#include "RGBController_HIDLampArray.h"

#include "fake_hidapi.h"

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    fuzz_make_config_root();
    ResourceManager::get();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if(size < 2)
    {
        return 0;
    }
    size_t want = (size_t)data[0] | ((size_t)data[1] << 8);
    if(want > HID_API_MAX_REPORT_DESCRIPTOR_SIZE)
    {
        want = HID_API_MAX_REPORT_DESCRIPTOR_SIZE;
    }
    if(want > size - 2)
    {
        want = size - 2;
    }
    fake_hid_reset(data, size, 2, data + 2, want);

    hid_device *dev = fake_hid_device();
    HIDLampArrayController *controller = new HIDLampArrayController(dev, "/dev/hidraw-fuzz");
    if(controller->GetLampCount() > 0)
    {
        RGBController_HIDLampArray *rgb = new RGBController_HIDLampArray(controller);
        rgb->DeviceUpdateLEDs();
        for(unsigned int z = 0; z < rgb->GetZoneCount(); z++)
        {
            rgb->DeviceUpdateZoneLEDs((int)z);
        }
        if(rgb->GetLEDCount() > 0)
        {
            rgb->DeviceUpdateSingleLED(0);
        }
        rgb->DeviceUpdateMode();
        delete rgb;
    }
    else
    {
        delete controller;
    }
    return 0;
}
