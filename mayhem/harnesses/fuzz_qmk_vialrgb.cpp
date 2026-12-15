// QMK keyboards running Vial firmware with the VialRGB protocol: QMKVialRGBController queries the
// keyboard over raw HID (protocol version, keyboard ID, supported effects, LED count and per-LED
// info, matrix layout) and RGBController_QMKVialRGB builds its zones/keymap from the answers
// (cf. upstream fix 15b784f6c6 "startup crash in VialRGB controller"). The answers come from the
// USB device, which is untrusted.
//
// The keyboard is simulated by the hidapi mock in fake_hidapi.h: every hid_read/hid_read_timeout
// answer is the next slice of the fuzz input (zeros once exhausted). Construction mirrors
// DetectQMKVialRGBControllers: the RGBController is only created when the controller reports the
// device as supported, then every LED-update entry point is driven once.
#include <stdint.h>
#include "fuzz_common.h"
#include "fake_hidapi.h"
#include "QMKVialRGBController.h"
#include "RGBController_QMKVialRGB.h"

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    fuzz_make_config_root();
    ResourceManager::get();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fake_hid_reset(data, size, 0, data, 0);

    QMKVialRGBController *controller = new QMKVialRGBController(fake_hid_device(), "/dev/hidraw-fuzz");
    if(controller->GetSupported())
    {
        RGBController_QMKVialRGB *rgb = new RGBController_QMKVialRGB(controller);
        // A colour the user picked. All-black (the initial buffer) is left out on purpose:
        // rgb2hsv() gives black hue -1, and CmdSendLEDs casts (unsigned)-1 * 256/360 to unsigned
        // char (QMKVialRGBController.cpp, float-cast-overflow) on every update, whatever the
        // device sent, which would hide every device-driven path behind one known bug.
        rgb->SetAllColors(0x00336699);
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
