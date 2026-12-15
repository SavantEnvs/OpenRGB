// Known-answer functional tests over the same OpenRGB core the harnesses fuzz, built with normal
// flags by build.sh and run by test.sh. Each check prints "PASS <name>" or "FAIL <name>".
//   - SDK binary device description: serialise a populated controller and parse it back, at
//     several protocol versions, and compare every field we set.
//   - JSON device description round trip (the profile format).
//   - Legacy .orp profile read through ProfileManager.
//   - JSON .json profile read through ProfileManager.
//   - SettingsManager load / set-from-string / modify-from-string.
// With "--write-seeds <dir>" it also writes the legacy and JSON profile files it reads as seeds.
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "ResourceManager.h"
#include "ProfileManager.h"
#include "SettingsManager.h"
#include "RGBController_Dummy.h"
#include "NetworkProtocol.h"
#include "nlohmann/json.hpp"

static int passed = 0, failed = 0;
static void check(bool ok, const std::string &name)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", name.c_str());
    (ok ? passed : failed)++;
}

class TestController : public RGBController_Dummy
{
public:
    TestController()
    {
        name = "Test Strip"; vendor = "ACME"; description = "Selftest"; version = "2.5";
        serial = "SN123"; location = "HID: /dev/test"; type = DEVICE_TYPE_LEDSTRIP;
        mode direct; direct.name = "Direct"; direct.value = 7; direct.flags = MODE_FLAG_HAS_PER_LED_COLOR;
        direct.color_mode = MODE_COLORS_PER_LED; modes.push_back(direct);
        mode breath; breath.name = "Breathing"; breath.value = 9;
        breath.flags = MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_MODE_SPECIFIC_COLOR;
        breath.speed_min = 1; breath.speed_max = 10; breath.speed = 4; breath.colors_min = 1;
        breath.colors_max = 2; breath.color_mode = MODE_COLORS_MODE_SPECIFIC;
        breath.colors.push_back(0x00112233); modes.push_back(breath);
        zone z; z.name = "Main"; z.type = ZONE_TYPE_LINEAR; z.leds_count = 3; z.leds_min = 1; z.leds_max = 10;
        zones.push_back(z);
        for(int i = 0; i < 3; i++) { led l; l.name = "LED " + std::to_string(i); l.value = 100 + i; leds.push_back(l); }
        SetupColors();
        colors[0] = 0x000000FF; colors[1] = 0x0000FF00; colors[2] = 0x00FF0000;
    }
};

static bool same_controller(RGBController *a, RGBController *b, bool check_colors)
{
    if(a->GetName() != b->GetName() || a->GetVendor() != b->GetVendor() || a->GetSerial() != b->GetSerial()
       || a->GetDescription() != b->GetDescription() || a->GetVersion() != b->GetVersion()
       || a->GetLocation() != b->GetLocation() || a->GetDeviceType() != b->GetDeviceType())
        return false;
    if(a->GetModeCount() != b->GetModeCount() || a->GetZoneCount() != b->GetZoneCount() || a->GetLEDCount() != b->GetLEDCount())
        return false;
    for(unsigned int m = 0; m < a->GetModeCount(); m++)
        if(a->GetModeName(m) != b->GetModeName(m) || a->GetModeSpeed(m) != b->GetModeSpeed(m)
           || a->GetModeColorsCount(m) != b->GetModeColorsCount(m))
            return false;
    for(unsigned int z = 0; z < a->GetZoneCount(); z++)
        if(a->GetZoneName(z) != b->GetZoneName(z) || a->GetZoneLEDsCount(z) != b->GetZoneLEDsCount(z))
            return false;
    for(unsigned int l = 0; l < a->GetLEDCount(); l++)
    {
        if(a->GetLEDName(l) != b->GetLEDName(l)) return false;
        if(check_colors && a->GetColor(l) != b->GetColor(l)) return false;
    }
    return true;
}

static std::vector<unsigned char> legacy_profile_bytes(RGBController *c, unsigned int version)
{
    std::vector<unsigned char> out(16, 0);
    memcpy(out.data(), "OPENRGB_PROFILE", 15);
    out.insert(out.end(), (unsigned char*)&version, (unsigned char*)&version + 4);
    unsigned int desc_size = RGBController::GetDeviceDescriptionSize(c, version);
    std::vector<unsigned char> desc(desc_size);
    RGBController::GetDeviceDescriptionData(desc.data(), c, version);
    unsigned int total = desc_size + 4;
    out.insert(out.end(), (unsigned char*)&total, (unsigned char*)&total + 4);
    out.insert(out.end(), desc.begin(), desc.end());
    return out;
}

static void write_bytes(const std::string &path, const std::vector<unsigned char> &b)
{
    std::ofstream f(path, std::ios::binary);
    f.write((const char*)b.data(), b.size());
}

int main(int argc, char **argv)
{
    std::string seed_dir = (argc == 3 && std::string(argv[1]) == "--write-seeds") ? argv[2] : "";
    char tmpl[] = "/tmp/openrgb-selftest-XXXXXX";
    const char *root = mkdtemp(tmpl);
    if(!root) { perror("mkdtemp"); return 2; }
    setenv("XDG_CONFIG_HOME", root, 1);
    ResourceManager::get();

    TestController src;

    // 1. SDK binary description round trip at several protocol versions.
    const unsigned int versions[] = { 3, 4, 5, OPENRGB_SDK_PROTOCOL_VERSION };
    for(unsigned int v : versions)
    {
        unsigned int size = RGBController::GetDeviceDescriptionSize(&src, v);
        std::vector<unsigned char> buf(size);
        unsigned char *end = RGBController::GetDeviceDescriptionData(buf.data(), &src, v);
        RGBController_Dummy dst;
        RGBController::SetDeviceDescription(buf.data(), size, &dst, v);
        check(end == buf.data() + size && same_controller(&src, &dst, true), "sdk_description_v" + std::to_string(v));
    }
    check(RGBController::GetDeviceDescriptionSize(&src, OPENRGB_SDK_PROTOCOL_VERSION) > 64, "sdk_description_size");

    // 2. JSON description round trip.
    {
        nlohmann::json j = RGBController::GetDeviceDescriptionJSON(&src);
        RGBController_Dummy dst;
        RGBController::SetDeviceDescriptionJSON(j, &dst);
        check(j["name"] == "Test Strip" && same_controller(&src, &dst, true), "json_description_roundtrip");
    }

    // 3. Legacy binary profile through ProfileManager.
    std::string pdir = std::string(root) + "/pm";
    mkdir(pdir.c_str(), 0700);
    ProfileManager pm(pdir);
    {
        std::vector<unsigned char> b = legacy_profile_bytes(&src, OPENRGB_SDK_PROTOCOL_VERSION);
        write_bytes(pdir + "/legacy.orp", b);
        if(!seed_dir.empty()) write_bytes(seed_dir + "/legacy_v" + std::to_string(OPENRGB_SDK_PROTOCOL_VERSION) + ".orp", b);
        std::vector<RGBController*> list = pm.GetControllerListFromLegacyProfile("legacy", false);
        check(list.size() == 1 && same_controller(&src, list[0], true), "legacy_profile_orp");
        for(RGBController *c : list) delete c;
        std::vector<unsigned char> b3 = legacy_profile_bytes(&src, 3);
        if(!seed_dir.empty()) write_bytes(seed_dir + "/legacy_v3.orp", b3);
        write_bytes(pdir + "/bad.orp", std::vector<unsigned char>(b.begin(), b.begin() + 10));
        check(pm.GetControllerListFromLegacyProfile("bad", false).empty(), "legacy_profile_bad_header");
    }

    // 4. JSON profile through ProfileManager.
    {
        nlohmann::json profile;
        profile["profile_version"] = OPENRGB_SDK_PROTOCOL_VERSION;
        profile["controllers"][0] = RGBController::GetDeviceDescriptionJSON(&src);
        std::string text = profile.dump(4);
        write_bytes(pdir + "/profiles/jprof.json", std::vector<unsigned char>(text.begin(), text.end()));
        if(!seed_dir.empty()) write_bytes(seed_dir + "/profile.json", std::vector<unsigned char>(text.begin(), text.end()));
        std::vector<RGBController*> list = pm.GetControllerListFromProfileName("jprof");
        check(list.size() == 1 && same_controller(&src, list[0], true), "json_profile");
        for(RGBController *c : list) delete c;
    }

    // 5. SettingsManager.
    {
        std::string spath = std::string(root) + "/settings.json";
        std::string text = "{\"Fuzz\":{\"level\":3,\"name\":\"abc\"},\"Other\":{\"on\":true}}";
        write_bytes(spath, std::vector<unsigned char>(text.begin(), text.end()));
        if(!seed_dir.empty()) write_bytes(seed_dir + "/settings.json", std::vector<unsigned char>(text.begin(), text.end()));
        SettingsManager sm;
        sm.LoadSettings(spath);
        nlohmann::json f = sm.GetSettings("Fuzz");
        check(f.contains("level") && f["level"] == 3 && f["name"] == "abc", "settings_load");
        sm.SetSettingsFromJsonString("{\"Fuzz\":{\"level\":9}}");
        f = sm.GetSettings("Fuzz");
        check(f["level"] == 9 && !f.contains("name"), "settings_set_from_string");
        sm.ModifySettingsFromJsonString("{\"Fuzz\":{\"name\":\"xyz\"}}");
        f = sm.GetSettings("Fuzz");
        check(f["level"] == 9 && f["name"] == "xyz", "settings_modify_from_string");
        check(sm.GetSettings("Other")["on"] == true, "settings_other_key");
    }

    printf("RESULT passed=%d failed=%d\n", passed, failed);
    fflush(stdout);
    _exit(failed ? 1 : 0);
}
