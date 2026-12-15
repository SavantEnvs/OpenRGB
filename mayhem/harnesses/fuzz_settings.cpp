// Settings store: SettingsManager::LoadSettings (OpenRGB.json) and the JSON-string setters that the
// SDK server feeds with client-supplied text (SetSettingsFromJsonString /
// ModifySettingsFromJsonString), followed by GetSettings for the registered keys.
// A fresh SettingsManager is built per input, so no state carries over between inputs; it is
// never saved, so nothing is written back.
#include <stdint.h>
#include "fuzz_common.h"
#include "SettingsManager.h"
#include "nlohmann/json.hpp"

static std::string settings_path;

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    std::string root = fuzz_make_config_root();
    ResourceManager::get();
    settings_path = root + "/fuzz_settings.json";
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    SettingsManager sm;

    nlohmann::json schema;
    schema["enabled"]["type"]   = "bool";
    schema["level"]["type"]     = "integer";
    schema["level"]["minimum"]  = 0;
    schema["name"]["type"]      = "string";
    sm.RegisterSettingsSchema("Fuzz", "Fuzz", schema);
    nlohmann::json schema2;
    schema2["port"]["type"]     = "integer";
    sm.RegisterSettingsSchemaIgnoreFilter("Server", "Server", schema2);

    if(fuzz_write_file(settings_path, data, size))
    {
        sm.LoadSettings(settings_path);
        unlink(settings_path.c_str());
    }
    (void)sm.GetSettings("Fuzz").dump();
    (void)sm.GetSettings("Server").dump();

    std::string text((const char*)data, size);
    sm.SetSettingsFromJsonString(text);
    sm.ModifySettingsFromJsonString(text);
    (void)sm.GetSettings("Fuzz").dump();
    return 0;
}
