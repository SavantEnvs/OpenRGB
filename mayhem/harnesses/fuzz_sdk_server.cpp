// OpenRGB SDK server (TCP, default port 6742): NetworkServer's listener reads "ORGB" packets from a
// remote client and dispatches them (protocol version/client name/flags, controller data and IDs,
// RGBController updates/resize/segments/configure, profile list/upload/download/load, settings
// get/set/modify, log manager). Any host that can reach the port controls these bytes.
//
// Once: start a NetworkServer on 127.0.0.1 (first free port from a pid-derived base) with the
// ResourceManager's ProfileManager and SettingsManager (both rooted in a private mkdtemp() dir)
// and two populated dummy controllers, then snapshot everything a client can change.
//
// Per input: restore that snapshot (controller modes/zones/LEDs/colors/flags/config, the config
// directory's files incl. profiles/ and OpenRGB.json, the SettingsManager's and ProfileManager's
// in-memory state, the log level and log buffer), connect, send the input as the client's byte
// stream while reading the server's replies, half-close, and read until the server closes the
// connection. Only the listening server, its threads and the controller objects are kept; their
// client-visible state is restored above, so each input's result depends only on that input.
//
// Worker queues: the listener hands controller requests and profile requests to worker threads,
// whose queue entries hold a raw pointer to the client's state; the listener frees that state as
// soon as it stops reading (EOF, bad magic, oversized packet), while queued work may still be
// pending. Left alone, that upstream lifetime race fires on almost every input, usually while a
// LATER input runs, so crashes are attributed to the wrong input. To keep every input
// self-contained, the harness interposes select() (the server's recv_select() calls it before each
// read on a client socket) and, on the server side of the harness's connection, first waits until
// every worker queue is empty and its worker idle. Every exit from the listener loop happens right
// after such a read, so a client's queued work always finishes before its state is freed. The race
// itself is a known upstream bug this target deliberately does not report.
#include <stdint.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>
// The harness reads/restores private state of NetworkServer (worker queues), ProfileManager and
// SettingsManager (in-memory state an input can change); no upstream file is modified.
#define private public
#include "NetworkServer.h"
#include "ProfileManager.h"
#include "SettingsManager.h"
#include "LogManager.h"
#undef private
#include "fuzz_common.h"
#include "RGBController_Dummy.h"

class FuzzController : public RGBController_Dummy
{
public:
    FuzzController(const char *dev_name, unsigned int leds_per_zone)
    {
        name        = dev_name;
        vendor      = "Fuzz";
        description = "Fuzz controller";
        version     = "1.0";
        serial      = "0001";
        location    = "fuzz";
        type        = DEVICE_TYPE_LEDSTRIP;

        mode direct;
        direct.name       = "Direct";
        direct.value      = 0;
        direct.flags      = MODE_FLAG_HAS_PER_LED_COLOR;
        direct.color_mode = MODE_COLORS_PER_LED;
        modes.push_back(direct);

        mode breathing;
        breathing.name       = "Breathing";
        breathing.value      = 1;
        breathing.flags      = MODE_FLAG_HAS_SPEED | MODE_FLAG_HAS_MODE_SPECIFIC_COLOR;
        breathing.speed_min  = 0;
        breathing.speed_max  = 10;
        breathing.speed      = 5;
        breathing.colors_min = 1;
        breathing.colors_max = 2;
        breathing.color_mode = MODE_COLORS_MODE_SPECIFIC;
        breathing.colors.resize(1);
        modes.push_back(breathing);

        for(int z = 0; z < 2; z++)
        {
            zone new_zone;
            new_zone.name       = z ? "Strip" : "Single";
            new_zone.type       = z ? ZONE_TYPE_LINEAR : ZONE_TYPE_SINGLE;
            new_zone.leds_count = z ? leds_per_zone : 1;
            new_zone.leds_min   = z ? 1 : 1;
            new_zone.leds_max   = z ? 32 : 1;
            zones.push_back(new_zone);
        }
        for(unsigned int z = 0; z < zones.size(); z++)
        {
            for(unsigned int l = 0; l < zones[z].leds_count; l++)
            {
                led new_led;
                new_led.name  = zones[z].name + " LED " + std::to_string(l);
                new_led.value = l;
                leds.push_back(new_led);
            }
        }
        SetupColors();
        Snapshot();
    }

    // Everything a client can change through the SDK (modes, active mode, zones/segments/
    // matrix maps, LEDs, colors, flags/hidden, device-specific configuration, names).
    void Snapshot()
    {
        s_description = description; s_location = location; s_name = name; s_serial = serial;
        s_vendor = vendor; s_version = version; s_configuration = configuration;
        s_display_name = display_name; s_active_mode = active_mode; s_flags = flags; s_type = type;
        s_colors = colors; s_leds = leds; s_led_display_names = led_display_names;
        s_modes = modes; s_zones = zones;
    }

    void Reset()
    {
        std::unique_lock<std::shared_mutex> lock(AccessMutex);
        description = s_description; location = s_location; name = s_name; serial = s_serial;
        vendor = s_vendor; version = s_version; configuration = s_configuration;
        display_name = s_display_name; active_mode = s_active_mode; flags = s_flags; type = s_type;
        colors = s_colors; leds = s_leds; led_display_names = s_led_display_names;
        modes = s_modes; zones = s_zones;
    }

private:
    std::string              s_description, s_location, s_name, s_serial, s_vendor, s_version;
    std::string              s_configuration, s_display_name;
    int                      s_active_mode;
    controller_flags         s_flags;
    device_type              s_type;
    std::vector<RGBColor>    s_colors;
    std::vector<led>         s_leds;
    std::vector<std::string> s_led_display_names;
    std::vector<mode>        s_modes;
    std::vector<zone>        s_zones;
};

static unsigned short              server_port;
static NetworkServer              *server;
static std::vector<FuzzController*> fuzz_controllers;
static std::mutex                  listen_mutex;
static std::condition_variable     listen_cv;

// Snapshot of the state an input can change outside the controllers.
static std::filesystem::path       config_dir;
static std::filesystem::path       pristine_dir;
static nlohmann::json              pristine_settings;
static bool                        pristine_config_found;
static std::vector<std::string>    pristine_profile_list;
static std::string                 pristine_active_profile;
static bool                        pristine_base_color_enabled;
static RGBColor                    pristine_base_color;
static std::vector<RGBController*> pristine_active_controllers;
static std::vector<RGBController*> pristine_manual_controllers;
static unsigned int                pristine_log_level;

// NetworkServer calls this from its connection thread once listen() succeeded.
static void on_listening_changed(void *)
{
    std::lock_guard<std::mutex> lock(listen_mutex);
    listen_cv.notify_all();
}

// Wait until one worker's queue is empty and the worker is idle. The worker holds start_mutex
// for as long as it is processing and releases it only inside start_cv.wait(). Upstream's wait
// has no predicate, so an entry queued just before the worker blocks is not processed until the
// next notify (lost wakeup); notify again while entries are pending.
static void drain_worker(NetworkServerControllerThread *t)
{
    for(;;)
    {
        bool empty;
        {
            std::lock_guard<std::mutex> q(t->queue_mutex);
            empty = t->queue.empty();
        }
        if(empty && t->start_mutex.try_lock())
        {
            bool still_empty;
            {
                std::lock_guard<std::mutex> q(t->queue_mutex);
                still_empty = t->queue.empty();
            }
            t->start_mutex.unlock();
            if(still_empty)
            {
                return;
            }
        }
        t->start_cv.notify_all();
        std::this_thread::yield();
    }
}

static void drain_workers()
{
    std::vector<NetworkServerControllerThread*> threads;
    {
        std::shared_lock<std::shared_mutex> lock(server->controller_threads_mutex);
        threads = server->controller_threads;
    }
    threads.push_back(server->profilemanager_thread);
    for(NetworkServerControllerThread *t : threads)
    {
        if(t)
        {
            drain_worker(t);
        }
    }
}

// True for the server's end of a connection to our server (local port == server_port and
// connected); false for the listening socket, the harness's own end and anything else.
static bool is_server_client_socket(int fd)
{
    struct sockaddr_in local, peer;
    socklen_t len = sizeof(local);
    if(server_port == 0 || getsockname(fd, (struct sockaddr*)&local, &len) != 0 || local.sin_family != AF_INET
       || ntohs(local.sin_port) != server_port)
    {
        return false;
    }
    len = sizeof(peer);
    return getpeername(fd, (struct sockaddr*)&peer, &len) == 0;
}

typedef int (*select_fn)(int, fd_set*, fd_set*, fd_set*, struct timeval*);

// NetworkServer::recv_select() calls select() on the client socket before every recv(); drain the
// worker queues first (see the header comment). Everything else goes straight to libc.
extern "C" int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, struct timeval *timeout)
{
    static select_fn real_select = (select_fn)dlsym(RTLD_NEXT, "select");
    if(server && readfds && nfds > 0 && FD_ISSET(nfds - 1, readfds) && is_server_client_socket(nfds - 1))
    {
        drain_workers();
    }
    return real_select(nfds, readfds, writefds, exceptfds, timeout);
}

typedef void *(*dlopen_fn)(const char*, int);

// Packet GET_HID_DEVICE_INFO makes DetectionManager dlopen() the system's libhidapi-libusb with
// RTLD_DEEPBIND, which the sanitizer runtime refuses (it aborts the process), and which would
// enumerate the host's real HID devices. Behave as a host without that library: upstream handles
// the NULL handle (it then uses only the linked hidraw backend).
extern "C" void *dlopen(const char *filename, int flags)
{
    static dlopen_fn real_dlopen = (dlopen_fn)dlsym(RTLD_NEXT, "dlopen");
    if(filename && strstr(filename, "libhidapi"))
    {
        return nullptr;
    }
    return real_dlopen(filename, flags);
}

static void restore_state()
{
    for(FuzzController *c : fuzz_controllers)
    {
        c->Reset();
    }

    std::error_code ec;
    std::filesystem::remove_all(config_dir, ec);
    std::filesystem::copy(pristine_dir, config_dir, std::filesystem::copy_options::recursive, ec);
    if(ec)
    {
        fprintf(stderr, "fuzz_sdk_server: could not restore %s: %s\n", config_dir.c_str(), ec.message().c_str());
        abort();
    }

    SettingsManager *sm = ResourceManager::get()->GetSettingsManager();
    {
        std::lock_guard<std::mutex> lock(sm->mutex);
        sm->settings_data = pristine_settings;
        sm->config_found  = pristine_config_found;
    }

    ProfileManager *pm = (ProfileManager*)ResourceManager::get()->GetProfileManager();
    pm->profile_list                        = pristine_profile_list;
    pm->active_profile                      = pristine_active_profile;
    pm->active_base_color_enabled           = pristine_base_color_enabled;
    pm->active_base_color                   = pristine_base_color;
    pm->active_rgb_controllers              = pristine_active_controllers;
    pm->manually_configured_rgb_controllers = pristine_manual_controllers;

    server->profile_about_to_load_acks  = 0;
    server->profile_about_to_load_count = 0;

    LogManager::get()->SetLogLevel(pristine_log_level, true);
    LogManager::get()->ClearLogBuffer();
}

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    std::string root = fuzz_make_config_root();
    ResourceManager *rm = ResourceManager::get();

    std::vector<RGBController*> controllers;
    fuzz_controllers.push_back(new FuzzController("Fuzz Strip A", 8));
    fuzz_controllers.push_back(new FuzzController("Fuzz Strip B", 4));
    for(FuzzController *c : fuzz_controllers)
    {
        controllers.push_back(c);
    }

    server = new NetworkServer();
    server->SetHost("127.0.0.1");
    server->SetControllers(controllers);
    server->SetProfileManager(rm->GetProfileManager());
    server->SetSettingsManager(rm->GetSettingsManager());

    server->RegisterServerListeningChangeCallback(on_listening_changed, nullptr);

    // StartServer() binds synchronously (GetOnline() is true once a port was bound) and then
    // listens on its connection thread; block on the listening callback before the first input.
    unsigned short base    = 20000 + (unsigned short)(getpid() % 20000);
    bool           started = false;
    for(unsigned int attempt = 0; attempt < 200 && !started; attempt++)
    {
        unsigned short port = (unsigned short)(base + attempt);
        server->SetPort(port);
        server->StartServer();
        if(server->GetOnline())
        {
            std::unique_lock<std::mutex> lock(listen_mutex);
            listen_cv.wait(lock, []{ return server->GetListening(); });
            server_port = port;
            started     = true;
        }
        else
        {
            server->StopServer();
        }
    }
    if(!started)
    {
        fprintf(stderr, "fuzz_sdk_server: could not start NetworkServer\n");
        abort();
    }

    // Snapshot what an input can change.
    config_dir   = std::filesystem::path(root) / "OpenRGB";
    pristine_dir = std::filesystem::path(root + "-pristine");
    std::error_code ec;
    std::filesystem::create_directories(config_dir / "profiles", ec);
    std::filesystem::remove_all(pristine_dir, ec);
    std::filesystem::copy(config_dir, pristine_dir, std::filesystem::copy_options::recursive, ec);
    if(ec)
    {
        fprintf(stderr, "fuzz_sdk_server: could not snapshot %s: %s\n", config_dir.c_str(), ec.message().c_str());
        abort();
    }

    SettingsManager *sm = rm->GetSettingsManager();
    {
        std::lock_guard<std::mutex> lock(sm->mutex);
        pristine_settings     = sm->settings_data;
        pristine_config_found = sm->config_found;
    }
    ProfileManager *pm = (ProfileManager*)rm->GetProfileManager();
    pristine_profile_list       = pm->profile_list;
    pristine_active_profile     = pm->active_profile;
    pristine_base_color_enabled = pm->active_base_color_enabled;
    pristine_base_color         = pm->active_base_color;
    pristine_active_controllers = pm->active_rgb_controllers;
    pristine_manual_controllers = pm->manually_configured_rgb_controllers;
    pristine_log_level          = LogManager::get()->GetLogLevel();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    restore_state();

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if(sock < 0)
    {
        return 0;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(server_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if(connect(sock, (struct sockaddr*)&addr, sizeof(addr)) != 0)
    {
        close(sock);
        return 0;
    }
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);

    // Send the input while reading (and discarding) replies, so neither side's socket buffer can
    // fill up and block the server's workers; then half-close and read until the listener has
    // consumed the whole stream and closed the connection.
    size_t sent    = 0;
    bool   wr_open = true;
    char   buf[65536];
    for(;;)
    {
        if(wr_open && sent == size)
        {
            shutdown(sock, SHUT_WR);
            wr_open = false;
        }
        struct pollfd pfd;
        pfd.fd      = sock;
        pfd.events  = (short)(POLLIN | (wr_open ? POLLOUT : 0));
        pfd.revents = 0;
        if(poll(&pfd, 1, -1) < 0)
        {
            continue;
        }
        if(pfd.revents & (POLLIN | POLLHUP | POLLERR))
        {
            ssize_t n = recv(sock, buf, sizeof(buf), 0);
            if(n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            {
                break;
            }
        }
        if(wr_open && (pfd.revents & POLLOUT))
        {
            ssize_t n = send(sock, data + sent, size - sent, MSG_NOSIGNAL);
            if(n > 0)
            {
                sent += (size_t)n;
            }
            else if(n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            {
                wr_open = false;
            }
        }
    }
    close(sock);
    return 0;
}
