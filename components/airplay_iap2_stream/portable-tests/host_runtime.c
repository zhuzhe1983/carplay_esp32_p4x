/* SPDX-License-Identifier: GPL-3.0-or-later; test-only POSIX FreeRTOS seam. */
#include "host_runtime.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include <assert.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct host_task {
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    atomic_int state;
    bool deleted;
    void (*fn)(void *);
    void *context;
};
static _Thread_local TaskHandle_t current_task;
atomic_uint test_network_generation=1;
int test_address_family=AF_INET;
static SemaphoreHandle_t create_sem(StaticSemaphore_t *s,unsigned value,bool dynamic) {
    memset(s,0,sizeof(*s));
    assert(!pthread_mutex_init(&s->mutex,NULL)); assert(!pthread_cond_init(&s->changed,NULL));
    s->value=value; s->dynamic=dynamic; return s;
}
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *s) {return create_sem(s,1,false);}
SemaphoreHandle_t xSemaphoreCreateBinary(void) {return create_sem(calloc(1,sizeof(StaticSemaphore_t)),0,true);}
int xSemaphoreTake(SemaphoreHandle_t s,uint32_t wait) {
    pthread_mutex_lock(&s->mutex);
    if (!wait && !s->value) {pthread_mutex_unlock(&s->mutex);return 0;}
    while(!s->value) pthread_cond_wait(&s->changed,&s->mutex);
    --s->value;pthread_mutex_unlock(&s->mutex);return 1;
}
int xSemaphoreGive(SemaphoreHandle_t s) {
    pthread_mutex_lock(&s->mutex);++s->value;pthread_cond_signal(&s->changed);pthread_mutex_unlock(&s->mutex);return 1;
}
void vSemaphoreDelete(SemaphoreHandle_t s) {
    assert(s->dynamic);pthread_mutex_destroy(&s->mutex);pthread_cond_destroy(&s->changed);free(s);
}
static void *trampoline(void *p) {
    current_task=p;current_task->fn(current_task->context);return NULL;
}
int xTaskCreateWithCaps(void (*fn)(void *),const char *name,unsigned stack,void *ctx,
                        unsigned priority,TaskHandle_t *out,unsigned caps) {
    (void)name;(void)stack;(void)priority;
    assert(caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
    TaskHandle_t t=calloc(1,sizeof(*t));if(!t)return 0;
    pthread_mutex_init(&t->mutex,NULL);pthread_cond_init(&t->changed,NULL);
    t->fn=fn;t->context=ctx;atomic_init(&t->state,eRunning);*out=t;
    assert(!pthread_create(&t->thread,NULL,trampoline,t));return 1;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) {return current_task;}
TickType_t xTaskGetTickCount(void) {
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (TickType_t)((uint64_t)t.tv_sec*1000+t.tv_nsec/1000000);
}
void vTaskDelay(TickType_t ms) {
    struct timespec t={.tv_sec=ms/1000,.tv_nsec=(long)(ms%1000)*1000000};nanosleep(&t,NULL);
}
void vTaskSuspend(TaskHandle_t t) {
    if(!t)t=current_task;assert(t==current_task);
    pthread_mutex_lock(&t->mutex);atomic_store(&t->state,eSuspended);
    while(!t->deleted)pthread_cond_wait(&t->changed,&t->mutex);
    pthread_mutex_unlock(&t->mutex);pthread_exit(NULL);
}
eTaskState eTaskGetState(TaskHandle_t t) {return (eTaskState)atomic_load(&t->state);}
void vTaskDeleteWithCaps(TaskHandle_t t) {
    assert(t!=current_task && eTaskGetState(t)==eSuspended);
    pthread_mutex_lock(&t->mutex);t->deleted=true;pthread_cond_signal(&t->changed);pthread_mutex_unlock(&t->mutex);
    pthread_join(t->thread,NULL);pthread_mutex_destroy(&t->mutex);pthread_cond_destroy(&t->changed);free(t);
}
uint32_t net_port_network_generation(void) {return atomic_load(&test_network_generation);}
bool net_port_local_address_native(struct sockaddr_storage *p,socklen_t *n,int family,uint16_t port) {
    memset(p,0,sizeof(*p));if(family==AF_UNSPEC)family=test_address_family;
    if(family==AF_INET) {
        struct sockaddr_in *v=(struct sockaddr_in *)p;v->sin_family=AF_INET;v->sin_port=htons(port);
        v->sin_addr.s_addr=htonl(INADDR_LOOPBACK);*n=sizeof(*v);return true;
    }
    if(family==AF_INET6) {
        struct sockaddr_in6 *v=(struct sockaddr_in6 *)p;v->sin6_family=AF_INET6;v->sin6_port=htons(port);
        v->sin6_addr=in6addr_loopback;*n=sizeof(*v);return true;
    }
    return false;
}
/* A fixed test shared secret belongs only to this test provider, not firmware. */
airplay_pair_verify_result_t airplay_rtsp_pairing_derive_data_stream_keys(
    const airplay_rtsp_pairing_t *p,const char *seed,size_t n,uint8_t out[32],uint8_t in[32]) {
    if(!p||!p->verified||!seed||n>128||(n&&memchr(seed,0,n)))return AIRPLAY_PAIR_VERIFY_STATE_ERROR;
    unsigned char shared[32],salt[143];memset(shared,7,32);memcpy(salt,"DataStream-Salt",15);
    if(n)memcpy(salt+15,seed,n);
    const mbedtls_md_info_t *md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    static const unsigned char o[]="DataStream-Output-Encryption-Key",i[]="DataStream-Input-Encryption-Key";
    assert(!mbedtls_hkdf(md,salt,n+15,shared,32,o,sizeof(o)-1,out,32));
    assert(!mbedtls_hkdf(md,salt,n+15,shared,32,i,sizeof(i)-1,in,32));
    return AIRPLAY_PAIR_VERIFY_OK;
}
