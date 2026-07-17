#ifndef RDPSND_CHANNEL_H
#define RDPSND_CHANNEL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Debug logger shared with rdp_client.c (no-op in release builds). */
void bb_rdpsnd_debug_log(const char* fmt, ...);

#ifdef WITH_FREERDP
#include <freerdp/freerdp.h>

/*
 * In-app rdpsnd (MS-RDPEA audio playback) static virtual channel. The
 * bundled FreeRDP build ships without the rdpsnd client plugin, so the
 * protocol handling and QNX QSA playback live here and the channel is
 * registered through this direct entry point.
 */
BOOL bb_rdpsnd_channel_load(rdpChannels* channels, rdpSettings* settings);
#endif

#ifdef __cplusplus
}
#endif

#endif
