// Govee LAN API: GoveeController::ReceiveBroadcast() parses the UDP JSON datagrams Govee devices
// send to port 4002 ({"msg":{"cmd":"scan"|"status"|"devStatus","data":{...}}}: device identity and
// versions, the base64 Razer B2 status, the initial power/brightness/color). The shared receive
// thread (ReceiveBroadcastThreadFunction) hands every datagram that arrives on the port to every
// controller, with the sender's IP; any host on the LAN can send them.
//
// Per input: a fresh GoveeController for 127.0.0.1 (the broadcast port is never opened, so the
// constructor sends nothing and does not wait), then the input is delivered as the datagrams a
// device would send, split at NUL bytes (one datagram may not exceed the receive thread's
// 1024-byte buffer, so longer pieces are truncated as recvfrom() would), each in its own
// exactly-sized heap buffer from the controller's own IP. The getters RGBController_Govee reads
// afterwards are called on the result. Nothing is kept across inputs (the log buffer is cleared).
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>
#include "fuzz_common.h"
#include "GoveeController.h"
#include "LogManager.h"

static const size_t GOVEE_RECV_BUF_SIZE = 1024; // recv_buf in ReceiveBroadcastThreadFunction()

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    fuzz_make_config_root();
    ResourceManager::get();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    // The constructor logs a warning per controller (no scan reply); keep the log buffer from
    // growing across inputs.
    LogManager::get()->ClearLogBuffer();

    const std::string ip = "127.0.0.1";
    GoveeController   controller(ip);

    size_t start = 0;
    while(start < size)
    {
        const uint8_t *nul = (const uint8_t *)memchr(data + start, 0, size - start);
        size_t         end = nul ? (size_t)(nul - data) : size;
        size_t         len = end - start;
        if(len > GOVEE_RECV_BUF_SIZE)
        {
            len = GOVEE_RECV_BUF_SIZE;
        }
        if(len > 0)
        {
            std::vector<char> datagram(data + start, data + start + len);
            controller.ReceiveBroadcast(datagram.data(), (int)datagram.size(), ip);
        }
        start = end + 1;
    }

    volatile size_t sink = controller.GetSku().size() + controller.GetVersion().size()
                         + controller.GetDeviceId().size() + controller.GetLocation().size();
    bool         on         = false;
    unsigned int brightness = 0;
    RGBColor     color      = 0;
    sink += controller.GetInitialState(on, brightness, color) ? (on + brightness + color) : 0;
    sink += controller.SupportsRazerStatus() + controller.RazerInitiallyArmed();
    (void)sink;
    return 0;
}
