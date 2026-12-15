// A simulated HID device for the device-controller harnesses: defines the hidapi entry points the
// controllers call (this replaces the hidapi library's device I/O, i.e. mocks the environment; no
// OpenRGB code is replaced). Reads are served from the current fuzz input; writes succeed.
// Include from exactly one translation unit per binary.
#pragma once
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <hidapi.h>

static const uint8_t *cur_data;
static size_t         cur_size;
static size_t         cur_pos;
static size_t         desc_len;
static const uint8_t *desc_ptr;
static int            fake_dev_storage;

// Serve the report descriptor from desc[0..dlen) and every read from data[pos..size).
static void fake_hid_reset(const uint8_t *data, size_t size, size_t pos, const uint8_t *desc, size_t dlen)
{
    cur_data = data;
    cur_size = size;
    cur_pos  = pos;
    desc_ptr = desc;
    desc_len = dlen;
}

static hid_device *fake_hid_device()
{
    return (hid_device *)&fake_dev_storage;
}

static void take(unsigned char *out, size_t n)
{
    for(size_t i = 0; i < n; i++)
    {
        out[i] = (cur_pos < cur_size) ? cur_data[cur_pos++] : 0;
    }
}

extern "C" {
int HID_API_EXPORT_CALL hid_get_report_descriptor(hid_device *, unsigned char *buf, size_t buf_size)
{
    size_t n = desc_len < buf_size ? desc_len : buf_size;
    memcpy(buf, desc_ptr, n);
    return (int)n;
}
int HID_API_EXPORT_CALL hid_get_feature_report(hid_device *, unsigned char *data, size_t length)
{
    if(length == 0)
    {
        return 0;
    }
    take(data + 1, length - 1);     // data[0] keeps the requested report ID, as hidapi does
    return (int)length;
}
int HID_API_EXPORT_CALL hid_send_feature_report(hid_device *, const unsigned char *, size_t length)
{
    return (int)length;
}
int HID_API_EXPORT_CALL hid_write(hid_device *, const unsigned char *, size_t length)
{
    return (int)length;
}
int HID_API_EXPORT_CALL hid_read(hid_device *, unsigned char *data, size_t length)
{
    take(data, length);
    return (int)length;
}
int HID_API_EXPORT_CALL hid_read_timeout(hid_device *dev, unsigned char *data, size_t length, int)
{
    return hid_read(dev, data, length);
}
static int fake_string(wchar_t *s, size_t maxlen, const wchar_t *v)
{
    if(maxlen == 0)
    {
        return -1;
    }
    wcsncpy(s, v, maxlen - 1);
    s[maxlen - 1] = 0;
    return 0;
}
int HID_API_EXPORT_CALL hid_get_product_string(hid_device *, wchar_t *s, size_t n)      { return fake_string(s, n, L"Fuzz LampArray"); }
int HID_API_EXPORT_CALL hid_get_manufacturer_string(hid_device *, wchar_t *s, size_t n) { return fake_string(s, n, L"Fuzz"); }
int HID_API_EXPORT_CALL hid_get_serial_number_string(hid_device *, wchar_t *s, size_t n){ return fake_string(s, n, L"0001"); }
void HID_API_EXPORT_CALL hid_close(hid_device *) {}
}

