#include "network_settings.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    assert(sc_wifi_credentials_valid("Home", "12345678"));
    assert(sc_wifi_credentials_valid("开放网络", ""));
    assert(!sc_wifi_credentials_valid(NULL, "12345678"));
    assert(!sc_wifi_credentials_valid("", "12345678"));
    assert(!sc_wifi_credentials_valid("Home", "1234567"));
    assert(!sc_wifi_credentials_valid("Home\n", "12345678"));
    assert(!sc_wifi_credentials_valid("Home", "1234\n678"));
    assert(!sc_wifi_credentials_valid("Home", "密码密码密码密码"));
    char name[34], pass[66];
    memset(name, 'a', 33); name[32] = 0;
    memset(pass, 'a', 65); pass[63] = 0;
    assert(sc_wifi_credentials_valid(name, pass));
    name[32] = 'a'; name[33] = 0;
    assert(!sc_wifi_credentials_valid(name, pass));
    pass[63] = 'f'; pass[64] = 0;
    assert(sc_wifi_credentials_valid("Home", pass));
    pass[63] = 'g'; assert(!sc_wifi_credentials_valid("Home", pass));
    pass[63] = 'f'; pass[64] = 'f'; pass[65] = 0;
    assert(!sc_wifi_credentials_valid("Home", pass));
    /* Chinese names are limited by bytes, not JS's character count. */
    assert(sc_wifi_credentials_valid("一二三四五六七八九十", "12345678"));
    assert(!sc_wifi_credentials_valid("一二三四五六七八九十百", "12345678"));
    const uint32_t ap = 0xc0a80401, mask = 0xffffff00;
    assert(!sc_wifi_subnets_overlap(ap, mask, 0xc0a8c802, mask));
    assert(sc_wifi_subnets_overlap(ap, mask, 0xc0a80419, mask));
    assert(sc_wifi_subnets_overlap(ap, mask, 0xc0a80102, 0xffff0000));
    assert(sc_wifi_subnets_overlap(ap, mask, 0xc0a80481, 0xffffff80));
    assert(!sc_wifi_subnets_overlap(ap, mask, 0x0a000002, 0xff000000));
    puts("Wi-Fi settings: UTF-8 SSID byte limit, open/WPA/PSK validation, overlapping subnets passed");
}
