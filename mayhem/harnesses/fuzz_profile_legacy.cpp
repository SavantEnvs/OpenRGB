// Legacy binary profile reader (.orp): ProfileManager::GetControllerListFromLegacyProfile, which
// parses the OPENRGB_PROFILE header and then each size-prefixed controller blob through
// RGBController::SetDeviceDescription (modes, zones, segments, LEDs, matrix maps, colors).
// Profiles are files users download and share, so their bytes are untrusted.
#include <stdint.h>
#include <vector>
#include "fuzz_common.h"
#include "ProfileManager.h"
#include "RGBController.h"

static ProfileManager *pm;
static std::string     profile_path;

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    std::string root = fuzz_make_config_root();
    ResourceManager::get();
    std::string dir = root + "/legacy";
    mkdir(dir.c_str(), 0700);
    pm = new ProfileManager(dir);
    profile_path = dir + "/fuzz.orp";
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if(!fuzz_write_file(profile_path, data, size))
    {
        return 0;
    }
    std::vector<RGBController*> controllers = pm->GetControllerListFromLegacyProfile("fuzz", false);
    for(RGBController *c : controllers)
    {
        delete c;
    }
    unlink(profile_path.c_str());
    return 0;
}
