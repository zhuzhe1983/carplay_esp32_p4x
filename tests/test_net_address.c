/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

#include "net_port_address.h"

static struct sockaddr_storage loopback(int family)
{
    struct sockaddr_storage address = {0};
    if (family == AF_INET) {
        struct sockaddr_in native = {.sin_family = AF_INET};
#ifdef __APPLE__
        native.sin_len = sizeof(native);
#endif
        native.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        memcpy(&address, &native, sizeof(native));
    } else {
        struct sockaddr_in6 native = {.sin6_family = AF_INET6};
#ifdef __APPLE__
        native.sin6_len = sizeof(native);
#endif
        native.sin6_addr = in6addr_loopback;
        memcpy(&address, &native, sizeof(native));
    }
    return address;
}

static void check_family(int family, socklen_t expected)
{
    struct sockaddr_storage address = loopback(family);
    assert(net_port_address_size(&address) == expected);
    assert(net_port_address_valid(&address, expected));
    assert(!net_port_address_valid(&address, expected - 1));
    assert(!net_port_address_valid(&address, sizeof(address) + 1));
    assert(net_port_address_set_port(&address, 65535));
    assert(net_port_address_port(&address) == 65535);
    struct sockaddr_storage peer = address;
    assert(net_port_address_set_port(&peer, 1234));
    assert(net_port_address_same_host(&address, expected, &peer, expected));
    assert(!net_port_address_same_host(&address, expected - 1, &peer, expected));
    if (family == AF_INET) {
        ((struct sockaddr_in *)&peer)->sin_addr.s_addr ^= htonl(1);
    } else {
        ((struct sockaddr_in6 *)&peer)->sin6_scope_id = 7;
        assert(net_port_address_set_port(&peer, 4321));
        assert(((const struct sockaddr_in6 *)&peer)->sin6_scope_id == 7);
        assert(!net_port_address_same_host(&address, expected, &peer, expected));
        ((struct sockaddr_in6 *)&address)->sin6_scope_id = 7;
        assert(net_port_address_same_host(&address, expected, &peer, expected));
        ((struct sockaddr_in6 *)&peer)->sin6_addr.s6_addr[15] ^= 1;
    }
    assert(!net_port_address_same_host(&address, expected, &peer, expected));
}

/* Exercise the canonical family lengths with real native sockets as well as
 * structure checks. IPv4 must travel through AF_INET, never mapped IPv6. */
static void check_datagram(int family)
{
    struct sockaddr_storage address = loopback(family);
    int receiver = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    int sender = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    assert(receiver >= 0 && sender >= 0);
    struct timeval timeout = {.tv_sec = 1};
    assert(setsockopt(receiver, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    assert(bind(receiver, (struct sockaddr *)&address, net_port_address_size(&address)) == 0);
    socklen_t length = sizeof(address);
    assert(getsockname(receiver, (struct sockaddr *)&address, &length) == 0);
    assert(length == net_port_address_size(&address));
    assert(net_port_address_valid(&address, length));
    assert(net_port_address_port(&address) != 0);
    const char sent = 'x';
    assert(sendto(sender, &sent, 1, 0, (struct sockaddr *)&address, length) == 1);
    struct sockaddr_storage source = {0};
    socklen_t source_length = sizeof(source);
    char received = 0;
    assert(recvfrom(receiver, &received, 1, 0, (struct sockaddr *)&source, &source_length) == 1);
    assert(received == sent && source.ss_family == family);
    assert(source_length == net_port_address_size(&source));
    assert(net_port_address_same_host(&address, length, &source, source_length));
    close(sender);
    close(receiver);
}

int main(void)
{
    struct sockaddr_storage unknown = {0};
    assert(net_port_address_size(NULL) == 0);
    assert(net_port_address_port(NULL) == 0);
    assert(!net_port_address_set_port(NULL, 1));
    assert(!net_port_address_valid(NULL, 0));
    assert(net_port_address_size(&unknown) == 0);
    assert(net_port_address_port(&unknown) == 0);
    assert(!net_port_address_set_port(&unknown, 1));
    assert(!net_port_address_valid(&unknown, sizeof(unknown)));
    struct sockaddr_storage v4 = loopback(AF_INET), v6 = loopback(AF_INET6);
    assert(!net_port_address_same_host(&v4, sizeof(v4), &v6, sizeof(v6)));
    check_family(AF_INET, sizeof(struct sockaddr_in));
    check_family(AF_INET6, sizeof(struct sockaddr_in6));
    check_datagram(AF_INET);
    check_datagram(AF_INET6);
    puts("net address: IPv4/IPv6 lengths, ports, peer scope and UDP passed");
    return 0;
}
