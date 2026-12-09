#include "IPAddress.h"
#include "Print.h"
#include <cstdio>
#include <cstring>

const IPAddress INADDR_NONE(0, 0, 0, 0);

IPAddress::IPAddress()
{
    _address.dword = 0U;
}

IPAddress::IPAddress(uint8_t first_octet, uint8_t second_octet, uint8_t third_octet, uint8_t fourth_octet)
{
    _address.bytes[0] = first_octet;
    _address.bytes[1] = second_octet;
    _address.bytes[2] = third_octet;
    _address.bytes[3] = fourth_octet;
}

IPAddress::IPAddress(uint32_t address)
{
    _address.dword = address;
}

IPAddress::IPAddress(const uint8_t *address)
{
    if (address != nullptr) {
        std::memcpy(_address.bytes, address, sizeof(_address.bytes));
    } else {
        _address.dword = 0U;
    }
}

bool IPAddress::fromString(const char *address)
{
    if (address == nullptr) {
        return false;
    }
    uint16_t acc = 0U;
    uint8_t dots = 0U;
    bool has_digit = false;
    uint8_t bytes[4] = { 0, 0, 0, 0 };

    while (*address != '\0') {
        char c = *address++;
        if (c >= '0' && c <= '9') {
            acc = (uint16_t)(acc * 10U + (uint16_t)(c - '0'));
            if (acc > 255U) {
                return false;
            }
            has_digit = true;
        } else if (c == '.') {
            if (!has_digit || dots >= 3U) {
                return false;
            }
            bytes[dots++] = (uint8_t)acc;
            acc = 0U;
            has_digit = false;
        } else {
            return false;
        }
    }
    if (!has_digit || dots != 3U) {
        return false;
    }
    bytes[3] = (uint8_t)acc;
    std::memcpy(_address.bytes, bytes, sizeof(_address.bytes));
    return true;
}

IPAddress &IPAddress::operator=(const uint8_t *address)
{
    if (address != nullptr) {
        std::memcpy(_address.bytes, address, sizeof(_address.bytes));
    }
    return *this;
}

IPAddress &IPAddress::operator=(uint32_t address)
{
    _address.dword = address;
    return *this;
}

bool IPAddress::operator==(const uint8_t *addr) const
{
    return (addr != nullptr) && (std::memcmp(addr, _address.bytes, sizeof(_address.bytes)) == 0);
}

String IPAddress::toString() const
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (unsigned)_address.bytes[0],
                  (unsigned)_address.bytes[1],
                  (unsigned)_address.bytes[2],
                  (unsigned)_address.bytes[3]);
    return String(buf);
}

size_t IPAddress::printTo(Print &p) const
{
    size_t n = 0U;
    for (int i = 0; i < 3; ++i) {
        n += p.print(_address.bytes[i], DEC);
        n += p.print('.');
    }
    n += p.print(_address.bytes[3], DEC);
    return n;
}
