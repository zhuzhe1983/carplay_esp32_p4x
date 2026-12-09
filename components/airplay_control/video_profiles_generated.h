// Board-specific video budgets; keep /info templates and HID in sync.
#if CONFIG_BOARD_M5STACK_COREP4X
static const carplay_video_profile_t video_profiles[] = {
{320,320,16,"320x320",false,47,47},
{400,400,16,"400x400",true,47,47},
{480,480,16,"480x480",true,47,47},
};
#else
// Video encoding budgets retained from the upstream Tab5 decoder.
// Sila uses a 149:53 physical screen aspect (approximately 6.2 inches).
// Keep the advertised plist dimensions and HID layout height consistent.
static const carplay_video_profile_t video_profiles[] = {
{1024,192,16,"1024x192",false,149,53},
{890,240,16,"890x240",true,149,53},
{480,288,6,"480x288",true,149,53},
{1024,360,7,"1024x360",true,149,53},
{640,384,5,"640x384",true,149,53},
{852,480,5,"852x480",true,149,53},
{1024,576,5,"1024x576",true,149,53},
};
#endif
