#ifndef RDPSND_CHANNEL_H
#define RDPSND_CHANNEL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Debug logger shared with rdp_client.c (no-op in release builds). */
void bb_rdpsnd_debug_log(const char* fmt, ...);

#ifdef WITH_FREERDP
#include <freerdp/addin.h>
#include <freerdp/freerdp.h>

#define BB_RDPSND_DVC_PLUGIN_NAME "bb_rdpsnd_dvc"

/*
 * In-app rdpsnd (MS-RDPEA audio playback) static virtual channel. The
 * bundled FreeRDP build ships without the rdpsnd client plugin, so the
 * protocol handling and QNX QSA playback live here and the channel is
 * registered through this direct entry point.
 */
BOOL bb_rdpsnd_channel_load(rdpChannels* channels, rdpSettings* settings);

/* Addin provider used by drdynvc. It supplies the in-app
 * AUDIO_PLAYBACK_DVC plugin and delegates every other channel to the
 * bundled FreeRDP static provider. */
PVIRTUALCHANNELENTRY bb_rdpsnd_addin_provider(LPCSTR name, LPCSTR subsystem,
                                              LPCSTR type, DWORD flags);
#endif

#ifdef __cplusplus
}
#endif

#endif
