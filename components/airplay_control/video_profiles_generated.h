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
