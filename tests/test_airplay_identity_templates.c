// SPDX-License-Identifier: GPL-3.0-or-later
#include "airplay_identity_port.h"
#include "airplay_hid_descriptor.h"
#include "carplay_video_profile.h"
#include "video_profiles_generated.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *bytes;
    size_t length;
    uint16_t touch_height;
} template_context;

static esp_err_t provide(airplay_identity_config_t *config, void *context)
{
    static const airplay_mdns_txt_record_t txt[] = {{"features", "0"}};
    const template_context *source = context;
    *config = (airplay_identity_config_t){
        .rtsp_server = {.info_plist = source->bytes, .info_plist_len = source->length},
        .mdns_hostname = "host-test",
        .mdns_instance_name = "Host Test",
        .mdns_txt_records = txt,
        .mdns_txt_record_count = sizeof(txt) / sizeof(txt[0]),
        .device_identifier = "test-device",
        .public_key = "test-public-key",
        .source_version = "1.0",
        .main_touch_height_pixels = source->touch_height,
    };
    return ESP_OK;
}

static const carplay_video_profile_t *profile_for(uint16_t width, uint16_t height)
{
    for (size_t i = 0; i < sizeof(video_profiles) / sizeof(video_profiles[0]); ++i)
        if (video_profiles[i].width == width && video_profiles[i].height == height)
            return &video_profiles[i];
    return NULL;
}

static void check_template(const char *path, template_context *context)
{
    FILE *file = fopen(path, "rb");
    assert(file);
    assert(fseek(file, 0, SEEK_END) == 0);
    const long length = ftell(file);
    assert(length > 0 && (unsigned long)length <= AIRPLAY_RTSP_SESSION_INFO_MAX_BYTES);
    assert(fseek(file, 0, SEEK_SET) == 0);
    context->length = (size_t)length;
    context->bytes = malloc(context->length);
    assert(context->bytes);
    assert(fread(context->bytes, 1, context->length, file) == context->length);
    assert(fclose(file) == 0);

    airplay_bplist_doc_t doc;
    uint16_t width, height;
    assert(airplay_bplist_open(context->bytes, context->length, &doc) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_get_main_display_size(&doc, &width, &height) == AIRPLAY_BPLIST_OK);
    const carplay_video_profile_t *profile = profile_for(width, height);
    assert(profile);
    /* The UI/profile budget must match what the iPhone actually receives. */
    airplay_bplist_object_t root, devices, device, value, displays, display;
    uint64_t fps;
    assert(airplay_bplist_root(&doc, &root) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc, root, "displays", &displays) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_array_get(&doc, displays, 0, &display) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc, display, "maxFPS", &value) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_get_uint(&doc, value, &fps) == AIRPLAY_BPLIST_OK);
    assert(fps == profile->fps);
    /* Match the actual provider's layout height from production profiles,
     * independently of the Python normalizer and the descriptor being tested. */
    context->touch_height = (uint16_t)((uint32_t)width * profile->aspect_height / profile->aspect_width);
    airplay_identity_config_t config;
    const esp_err_t result = airplay_identity_port_get_config(&config);
    if (result != ESP_OK)
        fprintf(stderr, "%s: production identity validator rejected %ux%u, HID layout height %u (error=%d)\n",
                path, width, height, context->touch_height, result);
    assert(result == ESP_OK);
    assert(config.main_display_width_pixels == width && config.main_display_height_pixels == height);
    assert(config.main_touch_height_pixels == context->touch_height);

    /* A stale/wrong HID range must fail the actual integration boundary, even
     * though the binary plist and the rest of its identity remain valid. */
    const uint8_t *descriptor;
    size_t descriptor_length;
    assert(airplay_bplist_root(&doc, &root) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc, root, "hidDevices", &devices) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_array_get(&doc, devices, 0, &device) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_dict_get(&doc, device, "hidDescriptor", &value) == AIRPLAY_BPLIST_OK);
    assert(airplay_bplist_get_data(&doc, value, &descriptor, &descriptor_length) == AIRPLAY_BPLIST_OK);
    assert(descriptor_length == AIRPLAY_HID_TOUCH_DESCRIPTOR_BYTES);
    const size_t descriptor_offset = (size_t)(descriptor - context->bytes);
    assert(descriptor_offset <= context->length && descriptor_length <= context->length - descriptor_offset);
    uint8_t original[AIRPLAY_HID_TOUCH_DESCRIPTOR_BYTES], wrong[AIRPLAY_HID_TOUCH_DESCRIPTOR_BYTES];
    memcpy(original, descriptor, descriptor_length);
    size_t wrong_length;
    assert(airplay_hid_touch_descriptor_build(width, context->touch_height + 1,
                                             wrong, sizeof(wrong), &wrong_length));
    assert(wrong_length == descriptor_length);
    memcpy(context->bytes + descriptor_offset, wrong, wrong_length);
    assert(airplay_identity_port_get_config(&config) == ESP_ERR_INVALID_ARG);
    assert(config.rtsp_server.info_plist == NULL && config.rtsp_server.info_plist_len == 0);
    memcpy(context->bytes + descriptor_offset, original, descriptor_length);
    assert(airplay_identity_port_get_config(&config) == ESP_OK);
    printf("identity template: %s accepted; stale HID range rejected\n", path);
    free(context->bytes);
    context->bytes = NULL;
}

int main(int argc, char **argv)
{
    assert(argc > 1);
    template_context context = {0};
    const airplay_identity_provider_t provider = {.get_config = provide, .context = &context};
    assert(airplay_identity_port_register_provider(&provider) == ESP_OK);
    for (int i = 1; i < argc; ++i) check_template(argv[i], &context);
    printf("production identity validation: all %d capability templates passed\n", argc - 1);
    return 0;
}
