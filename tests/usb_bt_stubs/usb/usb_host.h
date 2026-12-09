#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef void *usb_host_client_handle_t;
typedef void *usb_device_handle_t;
typedef struct { uint8_t bLength,bDescriptorType,bDeviceClass,bDeviceSubClass,bDeviceProtocol; uint16_t idVendor,idProduct; } usb_device_desc_t;
typedef struct { uint8_t bLength,bDescriptorType; uint16_t wTotalLength; } usb_config_desc_t;
typedef struct { uint8_t bmRequestType,bRequest; uint16_t wValue,wIndex,wLength; } usb_setup_packet_t;
typedef struct usb_transfer usb_transfer_t;
struct usb_transfer {
    uint8_t *data_buffer;
    usb_device_handle_t device_handle;
    uint8_t bEndpointAddress;
    void (*callback)(usb_transfer_t *);
    void *context;
    int num_bytes,actual_num_bytes,status;
};
#define USB_TRANSFER_STATUS_COMPLETED 0
esp_err_t usb_host_transfer_alloc(size_t,int,usb_transfer_t **);
esp_err_t usb_host_transfer_free(usb_transfer_t *);
esp_err_t usb_host_transfer_submit(usb_transfer_t *);
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t,usb_transfer_t *);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t,usb_device_handle_t,uint8_t,uint8_t);
esp_err_t usb_host_interface_release(usb_host_client_handle_t,usb_device_handle_t,uint8_t);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t,uint8_t);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t,uint8_t);
