// JSON profile reader (.json, profile format v6+): ProfileManager::GetControllerListFromProfileName
// -> ReadProfileJSON -> GetControllerListFromProfileJson -> RGBController::SetDeviceDescriptionJSON
// and the zone/mode/segment/LED/matrix-map JSON setters. Profiles are user-shared files.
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
    std::string dir = root + "/jsonprof";
    mkdir(dir.c_str(), 0700);
    pm = new ProfileManager(dir);
    profile_path = dir + "/profiles/fuzz.json";
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if(!fuzz_write_file(profile_path, data, size))
    {
        return 0;
    }
    std::vector<RGBController*> controllers = pm->GetControllerListFromProfileName("fuzz");
    for(RGBController *c : controllers)
    {
        delete c;
    }
    unlink(profile_path.c_str());
    return 0;
}
