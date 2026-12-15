// Shared one-time setup for the OpenRGB harnesses.
//
// OpenRGB keeps its configuration (OpenRGB.json, Configuration.json, profiles/, logs/) under
// $XDG_CONFIG_HOME/OpenRGB. The harnesses point XDG_CONFIG_HOME at a fresh private directory made
// with mkdtemp() under $TMPDIR, so nothing outside that scratch directory is read or written, and
// then create the ResourceManager singleton the core code looks up (no hardware detection runs:
// detection only starts from main()/cli, which the harnesses do not link).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <sys/stat.h>
#include "ResourceManager.h"

static std::string fuzz_make_config_root()
{
    const char *tmp = getenv("TMPDIR");
    std::string tmpl = std::string((tmp && *tmp) ? tmp : "/tmp") + "/openrgb-fuzz-XXXXXX";
    char *buf = strdup(tmpl.c_str());
    if(mkdtemp(buf) == NULL)
    {
        perror("mkdtemp");
        abort();
    }
    std::string root(buf);
    free(buf);
    setenv("XDG_CONFIG_HOME", root.c_str(), 1);
    return root;
}

static bool fuzz_write_file(const std::string &path, const uint8_t *data, size_t size)
{
    FILE *f = fopen(path.c_str(), "wb");
    if(!f)
    {
        return false;
    }
    if(size && fwrite(data, 1, size, f) != size)
    {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}
