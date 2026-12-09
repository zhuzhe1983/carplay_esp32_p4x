// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>
struct Iap2Transport {
    void *context;
    bool (*write)(void *,const uint8_t *,size_t);
    int (*read)(void *,uint8_t *,size_t,unsigned);
};
enum class Iap2ClientMode { Wired, Bluetooth, AirPlay };
enum class Iap2ClientEvent { Authenticated, CredentialsSent, StartSent, Failed };
struct Iap2ClientOptions {
    Iap2ClientMode mode=Iap2ClientMode::Wired;
    void *context=nullptr;
    bool (*alive)(void *)=nullptr;
    void (*event)(void *,Iap2ClientEvent)=nullptr;
};
void iap2_client_run(const Iap2Transport &transport,uint32_t epoch,
                     const Iap2ClientOptions *options=nullptr);
