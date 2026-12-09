/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lwip/inet.h"
#include "lwip/sockets.h"

/* Only native IPv4/IPv6 addresses are accepted. Keep the caller's IPv6 scope
 * when copying an address or replacing its transport port. */
static inline socklen_t net_port_address_size(const struct sockaddr_storage *address)
{
    if (address == NULL) return 0;
    if (address->ss_family == AF_INET) return sizeof(struct sockaddr_in);
    if (address->ss_family == AF_INET6) return sizeof(struct sockaddr_in6);
    return 0;
}

static inline bool net_port_address_valid(const struct sockaddr_storage *address,
                                          socklen_t length)
{
    if (address == NULL || length < offsetof(struct sockaddr_storage, ss_family) +
                                         sizeof(address->ss_family)) return false;
    socklen_t expected = net_port_address_size(address);
    return expected != 0 && length >= expected && length <= sizeof(*address);
}

static inline uint16_t net_port_address_port(const struct sockaddr_storage *address)
{
    if (address == NULL) return 0;
    if (address->ss_family == AF_INET)
        return ntohs(((const struct sockaddr_in *)address)->sin_port);
    if (address->ss_family == AF_INET6)
        return ntohs(((const struct sockaddr_in6 *)address)->sin6_port);
    return 0;
}

static inline bool net_port_address_set_port(struct sockaddr_storage *address,
                                             uint16_t port)
{
    if (address == NULL) return false;
    if (address->ss_family == AF_INET) {
        ((struct sockaddr_in *)address)->sin_port = htons(port);
        return true;
    }
    if (address->ss_family == AF_INET6) {
        ((struct sockaddr_in6 *)address)->sin6_port = htons(port);
        return true;
    }
    return false;
}

/* Timing replies may originate from a different UDP port on the RTSP peer. */
static inline bool net_port_address_same_host(const struct sockaddr_storage *left,
                                               socklen_t left_length,
                                               const struct sockaddr_storage *right,
                                               socklen_t right_length)
{
    if (!net_port_address_valid(left, left_length) ||
        !net_port_address_valid(right, right_length) ||
        left->ss_family != right->ss_family) return false;
    if (left->ss_family == AF_INET) {
        const struct sockaddr_in *a = (const struct sockaddr_in *)left;
        const struct sockaddr_in *b = (const struct sockaddr_in *)right;
        return a->sin_addr.s_addr == b->sin_addr.s_addr;
    }
    const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)left;
    const struct sockaddr_in6 *b = (const struct sockaddr_in6 *)right;
    return a->sin6_scope_id == b->sin6_scope_id &&
           memcmp(&a->sin6_addr, &b->sin6_addr, sizeof(a->sin6_addr)) == 0;
}
