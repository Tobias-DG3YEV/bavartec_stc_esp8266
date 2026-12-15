// Where credentials may be sent. Pure C++ so it is unit-tested on the host
// (tools/test_auth.cpp); mqtt.ino wraps it for Arduino Strings.

#ifndef STC_POLICY_H
#define STC_POLICY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace stc {

// letters, digits, '-', '_' and '.', 1..253 characters
inline bool validHostname(const char *h) {
  const size_t n = h ? strlen(h) : 0;

  if (n == 0 || n > 253) {
    return false;
  }

  for (size_t i = 0; i < n; i++) {
    const char c = h[i];
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.';

    if (!ok) {
      return false;
    }
  }

  return true;
}

// Strict dotted quad: exactly four decimal numbers 0..255, nothing else.
inline bool parseIPv4(const char *s, uint8_t out[4]) {
  for (int part = 0; part < 4; part++) {
    if (*s < '0' || *s > '9') {
      return false;
    }

    unsigned value = 0;
    int digits = 0;

    while (*s >= '0' && *s <= '9') {
      value = value * 10 + static_cast<unsigned>(*s - '0');

      if (++digits > 3 || value > 255) {
        return false;
      }

      s++;
    }

    out[part] = static_cast<uint8_t>(value);

    if (part < 3) {
      if (*s != '.') {
        return false;
      }

      s++;
    }
  }

  return *s == '\0';
}

// RFC 1918 / loopback addresses and mDNS names stay inside the user's network.
inline bool hostIsLocal(const char *h) {
  const size_t n = strlen(h);

  if (n > 6) {
    const char *tail = h + n - 6;
    const char suffix[] = ".local";
    bool match = true;

    for (size_t i = 0; i < 6; i++) {
      const char c = tail[i] >= 'A' && tail[i] <= 'Z' ? static_cast<char>(tail[i] + 32) : tail[i];

      if (c != suffix[i]) {
        match = false;
        break;
      }
    }

    if (match) {
      return true;
    }
  }

  uint8_t ip[4];

  if (!parseIPv4(h, ip)) {
    return false;
  }

  return ip[0] == 10 || ip[0] == 127 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) || (ip[0] == 192 && ip[1] == 168);
}

// Credentials only go over TLS (8883, 443), except to a broker on the local network.
inline bool transportAllowed(const char *host, uint16_t port) {
  return port == 8883 || port == 443 || hostIsLocal(host);
}

} // namespace stc

#endif
