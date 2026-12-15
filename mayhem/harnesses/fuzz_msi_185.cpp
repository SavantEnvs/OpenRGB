// MSI Mystic Light 185-byte-report motherboard controllers: MSIMotherboard185Controller picks a
// board configuration from the USB product ID, reads the firmware versions and the 185-byte
// feature report holding the current zone/mode state, and RGBController_MSIMotherboard185 builds
// zones and modes from them (cf. upstream fix 65e04a5332 "crash when board config is null", i.e.
// an unknown product ID). The product ID and every report come from the USB device (untrusted).
//
// The board is simulated by the hidapi mock in fake_hidapi.h:
//   input[0..1]  little-endian USB product ID (the detector passes hid_device_info::product_id)
//   rest         the stream served to hid_get_feature_report / hid_read (zeros once exhausted)
// Construction mirrors DetectMSIMotherboardControllers: the RGBController is only created when
// the controller does not flag the firmware as too old, then the update entry points run once.
// The mainboard name the detector reads from DMI (local, root-only data) is a fixed string.
#include <stdint.h>
#include "fuzz_common.h"
#include "fake_hidapi.h"
#include "MSIMotherboard185Controller.h"
#include "RGBController_MSIMotherboard185.h"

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
    unsigned short pid = (unsigned short)(data[0] | (data[1] << 8));
    fake_hid_reset(data, size, 2, data, 0);

    MSIMotherboard185Controller *controller = new MSIMotherboard185Controller(fake_hid_device(), "/dev/hidraw-fuzz", pid, "MSI FUZZ BOARD");
    if(!controller->GetFirmwareVersionInvalid())
    {
        RGBController_MSIMotherboard185 *rgb = new RGBController_MSIMotherboard185(controller);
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
