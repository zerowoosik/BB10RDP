#include "rdpsnd_channel.h"

#ifdef WITH_FREERDP

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/asoundlib.h>

#include <freerdp/freerdp.h>
#include <freerdp/channels/rdpsnd.h>
#include <freerdp/client/channels.h>
#include <freerdp/dvc.h>
#include <freerdp/svc.h>
#include <winpr/stream.h>

/* MS-RDPEA message types (SNDPROLOG msgType) */
#define BB_SNDC_CLOSE 0x01
#define BB_SNDC_WAVE 0x02
#define BB_SNDC_SETVOLUME 0x03
#define BB_SNDC_SETPITCH 0x04
#define BB_SNDC_WAVECONFIRM 0x05
#define BB_SNDC_TRAINING 0x06
#define BB_SNDC_FORMATS 0x07
#define BB_SNDC_CRYPTKEY 0x08
#define BB_SNDC_WAVEENCRYPT 0x09
#define BB_SNDC_QUALITYMODE 0x0C
#define BB_SNDC_WAVE2 0x0D

#define BB_TSSNDCAPS_ALIVE 0x00000001u
#define BB_TSSNDCAPS_VOLUME 0x00000002u

#define BB_WAVE_FORMAT_PCM 0x0001u

#define BB_RDPSND_CLIENT_VERSION 0x0006u
#define BB_RDPSND_QUALITY_HIGH 0x0002u

#define BB_RDPSND_MAX_FORMATS 16u
#define BB_RDPSND_MAX_FORMAT_BYTES 64u
#define BB_RDPSND_MAX_QUEUE 48u
#define BB_RDPSND_MAX_PDU_SIZE (256u * 1024u)
#define BB_RDPSND_FRAG_SIZE 4096
#define BB_RDPSND_FRAGS_MAX 8

typedef struct
{
    UINT16 tag;
    UINT16 channels;
    UINT32 samples_per_sec;
    UINT32 avg_bytes_per_sec;
    UINT16 block_align;
    UINT16 bits_per_sample;
    BYTE raw[BB_RDPSND_MAX_FORMAT_BYTES];
    UINT32 raw_length;
} BbSndFormat;

typedef struct BbSndWave
{
    struct BbSndWave* next;
    UINT16 timestamp;
    BYTE block_no;
    UINT16 format_no;
    BYTE* data; /* NULL = close-device marker */
    UINT32 size;
} BbSndWave;

typedef struct
{
    CHANNEL_ENTRY_POINTS_FREERDP_EX entry_points;
    LPVOID init_handle;
    DWORD open_handle;
    bool channel_open;
    bool dynamic;
    IWTSVirtualChannel* dvc_channel;

    /* SVC fragment reassembly */
    BYTE* recv_buffer;
    UINT32 recv_capacity;
    UINT32 recv_length;
    UINT32 recv_total;

    /* protocol state */
    BbSndFormat formats[BB_RDPSND_MAX_FORMATS];
    unsigned int format_count;
    UINT16 server_version;
    bool expecting_wave;
    UINT16 wave_timestamp;
    UINT16 wave_format_no;
    BYTE wave_block_no;
    BYTE wave_first4[4];
    UINT32 wave_total;

    /* playback thread + queue */
    pthread_t thread;
    bool thread_started;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    BbSndWave* head;
    BbSndWave* tail;
    unsigned int queue_length;
    bool stop_thread;

    /* QSA device, owned by the playback thread */
    snd_pcm_t* pcm;
    int pcm_format_no; /* -1 = closed */
} BbRdpsndPlugin;

typedef struct BbRdpsndDvcPlugin BbRdpsndDvcPlugin;

typedef struct
{
    IWTSListenerCallback iface;
    BbRdpsndDvcPlugin* owner;
} BbRdpsndDvcListenerCallback;

typedef struct
{
    IWTSVirtualChannelCallback iface;
    BbRdpsndDvcPlugin* owner;
    IWTSVirtualChannel* channel;
} BbRdpsndDvcChannelCallback;

struct BbRdpsndDvcPlugin
{
    IWTSPlugin iface;
    IWTSVirtualChannelManager* manager;
    IWTSListener* listener;
    BbRdpsndDvcListenerCallback* listener_callback;
    BbRdpsndDvcChannelCallback* channel_callback;
    BbRdpsndPlugin* protocol;
};

static UINT16 bb_get_u16(const BYTE* p)
{
    return (UINT16)((UINT16)p[0] | ((UINT16)p[1] << 8));
}

static void bb_put_u16(BYTE* p, UINT16 v)
{
    p[0] = (BYTE)(v & 0xFF);
    p[1] = (BYTE)(v >> 8);
}

static void bb_put_u32(BYTE* p, UINT32 v)
{
    p[0] = (BYTE)(v & 0xFF);
    p[1] = (BYTE)((v >> 8) & 0xFF);
    p[2] = (BYTE)((v >> 16) & 0xFF);
    p[3] = (BYTE)((v >> 24) & 0xFF);
}

static BbRdpsndPlugin* bb_rdpsnd_alloc_protocol(void)
{
    BbRdpsndPlugin* plugin = (BbRdpsndPlugin*)calloc(1, sizeof(BbRdpsndPlugin));

    if (!plugin)
        return NULL;

    plugin->pcm_format_no = -1;
    pthread_mutex_init(&plugin->lock, NULL);
    pthread_cond_init(&plugin->cond, NULL);
    return plugin;
}

/* ------------------------------------------------------------------ */
/* channel send helpers                                               */

static bool bb_rdpsnd_send(BbRdpsndPlugin* plugin, const BYTE* data, UINT32 length)
{
    BYTE* copy;
    UINT rc;

    if (!plugin->channel_open)
        return false;

    if (plugin->dynamic)
    {
        if (!plugin->dvc_channel || !plugin->dvc_channel->Write)
            return false;

        rc = plugin->dvc_channel->Write(plugin->dvc_channel, length, data, NULL);
        if (rc != CHANNEL_RC_OK)
        {
            bb_rdpsnd_debug_log("rdpsnd_dvc_write_failed rc=%u", (unsigned int)rc);
            return false;
        }
        return true;
    }

    copy = (BYTE*)malloc(length);
    if (!copy)
        return false;

    memcpy(copy, data, length);
    /* pUserData == buffer so WRITE_COMPLETE/CANCELLED can free it */
    rc = plugin->entry_points.pVirtualChannelWriteEx(plugin->init_handle,
                                                     plugin->open_handle,
                                                     copy, length, copy);
    if (rc != CHANNEL_RC_OK)
    {
        free(copy);
        bb_rdpsnd_debug_log("rdpsnd_write_failed rc=%u", (unsigned int)rc);
        return false;
    }

    return true;
}

static void bb_rdpsnd_send_wave_confirm(BbRdpsndPlugin* plugin, UINT16 timestamp,
                                        BYTE block_no)
{
    BYTE pdu[8];

    pdu[0] = BB_SNDC_WAVECONFIRM;
    pdu[1] = 0;
    bb_put_u16(pdu + 2, 4);
    bb_put_u16(pdu + 4, timestamp);
    pdu[6] = block_no;
    pdu[7] = 0;
    bb_rdpsnd_send(plugin, pdu, sizeof(pdu));
}

static void bb_rdpsnd_send_training_confirm(BbRdpsndPlugin* plugin, UINT16 timestamp,
                                            UINT16 pack_size)
{
    BYTE pdu[8];

    pdu[0] = BB_SNDC_TRAINING;
    pdu[1] = 0;
    bb_put_u16(pdu + 2, 4);
    bb_put_u16(pdu + 4, timestamp);
    bb_put_u16(pdu + 6, pack_size);
    bb_rdpsnd_send(plugin, pdu, sizeof(pdu));
    bb_rdpsnd_debug_log("rdpsnd_training_confirm timestamp=%u pack_size=%u",
                        (unsigned int)timestamp, (unsigned int)pack_size);
}

static void bb_rdpsnd_send_client_formats(BbRdpsndPlugin* plugin)
{
    BYTE* pdu;
    UINT32 formats_bytes = 0;
    UINT32 body_size;
    UINT32 offset;
    unsigned int i;

    for (i = 0; i < plugin->format_count; i++)
        formats_bytes += plugin->formats[i].raw_length;

    body_size = 20u + formats_bytes;
    pdu = (BYTE*)malloc(4u + body_size);
    if (!pdu)
        return;

    pdu[0] = BB_SNDC_FORMATS;
    pdu[1] = 0;
    bb_put_u16(pdu + 2, (UINT16)body_size);
    bb_put_u32(pdu + 4, BB_TSSNDCAPS_ALIVE | BB_TSSNDCAPS_VOLUME); /* dwFlags */
    bb_put_u32(pdu + 8, 0xFFFFFFFFu);                              /* dwVolume */
    bb_put_u32(pdu + 12, 0);                                       /* dwPitch */
    bb_put_u16(pdu + 16, 0);                                       /* wDGramPort */
    bb_put_u16(pdu + 18, (UINT16)plugin->format_count);
    pdu[20] = 0; /* cLastBlockConfirmed */
    bb_put_u16(pdu + 21, BB_RDPSND_CLIENT_VERSION);
    pdu[23] = 0; /* bPad */

    offset = 24;
    for (i = 0; i < plugin->format_count; i++)
    {
        memcpy(pdu + offset, plugin->formats[i].raw, plugin->formats[i].raw_length);
        offset += plugin->formats[i].raw_length;
    }

    bb_rdpsnd_send(plugin, pdu, offset);
    free(pdu);

    if (plugin->server_version >= 6)
    {
        BYTE quality[8];

        quality[0] = BB_SNDC_QUALITYMODE;
        quality[1] = 0;
        bb_put_u16(quality + 2, 4);
        bb_put_u16(quality + 4, BB_RDPSND_QUALITY_HIGH);
        bb_put_u16(quality + 6, 0);
        bb_rdpsnd_send(plugin, quality, sizeof(quality));
    }

    bb_rdpsnd_debug_log("rdpsnd_client_formats_sent count=%u server_version=%u",
                        plugin->format_count, (unsigned int)plugin->server_version);
}

/* ------------------------------------------------------------------ */
/* QSA playback (playback thread only)                                */

static void bb_rdpsnd_qsa_close(BbRdpsndPlugin* plugin)
{
    if (!plugin->pcm)
        return;

    snd_pcm_plugin_playback_drain(plugin->pcm);
    snd_pcm_close(plugin->pcm);
    plugin->pcm = NULL;
    plugin->pcm_format_no = -1;
    bb_rdpsnd_debug_log("rdpsnd_qsa_closed");
}

static bool bb_rdpsnd_qsa_open(BbRdpsndPlugin* plugin, int format_no)
{
    const BbSndFormat* format;
    snd_pcm_channel_params_t params;
    int card = 0;
    int device = 0;
    int rc;

    if (format_no < 0 || (unsigned int)format_no >= plugin->format_count)
        return false;

    format = &plugin->formats[format_no];

    rc = snd_pcm_open_preferred(&plugin->pcm, &card, &device, SND_PCM_OPEN_PLAYBACK);
    if (rc < 0)
    {
        plugin->pcm = NULL;
        bb_rdpsnd_debug_log("rdpsnd_qsa_open_failed rc=%d", rc);
        return false;
    }

    snd_pcm_plugin_set_disable(plugin->pcm, PLUGIN_DISABLE_MMAP);

    memset(&params, 0, sizeof(params));
    params.channel = SND_PCM_CHANNEL_PLAYBACK;
    params.mode = SND_PCM_MODE_BLOCK;
    params.start_mode = SND_PCM_START_FULL;
    params.stop_mode = SND_PCM_STOP_STOP;
    params.buf.block.frag_size = BB_RDPSND_FRAG_SIZE;
    params.buf.block.frags_min = 1;
    params.buf.block.frags_max = BB_RDPSND_FRAGS_MAX;
    params.format.interleave = 1;
    params.format.format = (format->bits_per_sample == 8) ? SND_PCM_SFMT_U8
                                                          : SND_PCM_SFMT_S16_LE;
    params.format.rate = (int32_t)format->samples_per_sec;
    params.format.voices = (int32_t)format->channels;

    rc = snd_pcm_plugin_params(plugin->pcm, &params);
    if (rc < 0)
    {
        bb_rdpsnd_debug_log("rdpsnd_qsa_params_failed rc=%d rate=%u voices=%u bits=%u",
                            rc, (unsigned int)format->samples_per_sec,
                            (unsigned int)format->channels,
                            (unsigned int)format->bits_per_sample);
        snd_pcm_close(plugin->pcm);
        plugin->pcm = NULL;
        return false;
    }

    rc = snd_pcm_plugin_prepare(plugin->pcm, SND_PCM_CHANNEL_PLAYBACK);
    if (rc < 0)
    {
        bb_rdpsnd_debug_log("rdpsnd_qsa_prepare_failed rc=%d", rc);
        snd_pcm_close(plugin->pcm);
        plugin->pcm = NULL;
        return false;
    }

    plugin->pcm_format_no = format_no;
    bb_rdpsnd_debug_log("rdpsnd_qsa_opened format=%d rate=%u voices=%u bits=%u",
                        format_no, (unsigned int)format->samples_per_sec,
                        (unsigned int)format->channels,
                        (unsigned int)format->bits_per_sample);
    return true;
}

static bool bb_rdpsnd_qsa_recover(BbRdpsndPlugin* plugin)
{
    snd_pcm_channel_status_t status;

    memset(&status, 0, sizeof(status));
    status.channel = SND_PCM_CHANNEL_PLAYBACK;
    if (snd_pcm_plugin_status(plugin->pcm, &status) < 0)
        return false;

    if (status.status == SND_PCM_STATUS_READY ||
        status.status == SND_PCM_STATUS_UNDERRUN)
    {
        return snd_pcm_plugin_prepare(plugin->pcm, SND_PCM_CHANNEL_PLAYBACK) >= 0;
    }

    return status.status == SND_PCM_STATUS_RUNNING;
}

static void bb_rdpsnd_qsa_play(BbRdpsndPlugin* plugin, const BbSndWave* wave)
{
    UINT32 offset = 0;
    int retries = 0;

    if (plugin->pcm_format_no != (int)wave->format_no)
    {
        bb_rdpsnd_qsa_close(plugin);
        if (!bb_rdpsnd_qsa_open(plugin, (int)wave->format_no))
            return;
    }

    while (offset < wave->size)
    {
        ssize_t written = snd_pcm_plugin_write(plugin->pcm, wave->data + offset,
                                               wave->size - offset);
        if (written > 0)
        {
            offset += (UINT32)written;
            retries = 0;
            continue;
        }

        if (++retries > 4 || !bb_rdpsnd_qsa_recover(plugin))
        {
            bb_rdpsnd_debug_log("rdpsnd_qsa_write_dropped written=%d offset=%u size=%u",
                                (int)written, (unsigned int)offset,
                                (unsigned int)wave->size);
            break;
        }
    }
}

static UINT16 bb_rdpsnd_wave_duration_ms(const BbRdpsndPlugin* plugin,
                                         const BbSndWave* wave)
{
    UINT32 avg = 0;

    if (wave->format_no < plugin->format_count)
        avg = plugin->formats[wave->format_no].avg_bytes_per_sec;
    if (avg == 0)
        return 0;

    return (UINT16)(((uint64_t)wave->size * 1000u) / avg);
}

static void* bb_rdpsnd_thread_proc(void* arg)
{
    BbRdpsndPlugin* plugin = (BbRdpsndPlugin*)arg;

    for (;;)
    {
        BbSndWave* wave;

        pthread_mutex_lock(&plugin->lock);
        while (!plugin->stop_thread && !plugin->head)
            pthread_cond_wait(&plugin->cond, &plugin->lock);

        if (plugin->stop_thread)
        {
            pthread_mutex_unlock(&plugin->lock);
            break;
        }

        wave = plugin->head;
        plugin->head = wave->next;
        if (!plugin->head)
            plugin->tail = NULL;
        plugin->queue_length--;
        pthread_mutex_unlock(&plugin->lock);

        if (!wave->data)
        {
            /* close-device marker (SNDC_CLOSE or format list reset) */
            bb_rdpsnd_qsa_close(plugin);
            free(wave);
            continue;
        }

        bb_rdpsnd_qsa_play(plugin, wave);
        bb_rdpsnd_send_wave_confirm(plugin,
                                    (UINT16)(wave->timestamp +
                                             bb_rdpsnd_wave_duration_ms(plugin, wave)),
                                    wave->block_no);
        free(wave->data);
        free(wave);
    }

    bb_rdpsnd_qsa_close(plugin);
    return NULL;
}

/* Called from the channel thread. */
static void bb_rdpsnd_enqueue(BbRdpsndPlugin* plugin, BbSndWave* wave)
{
    BbSndWave* dropped = NULL;

    pthread_mutex_lock(&plugin->lock);
    if (plugin->stop_thread || !plugin->thread_started)
    {
        pthread_mutex_unlock(&plugin->lock);
        free(wave->data);
        free(wave);
        return;
    }

    if (wave->data && plugin->queue_length >= BB_RDPSND_MAX_QUEUE && plugin->head)
    {
        dropped = plugin->head;
        plugin->head = dropped->next;
        if (!plugin->head)
            plugin->tail = NULL;
        plugin->queue_length--;
    }

    wave->next = NULL;
    if (plugin->tail)
        plugin->tail->next = wave;
    else
        plugin->head = wave;
    plugin->tail = wave;
    plugin->queue_length++;
    pthread_cond_signal(&plugin->cond);
    pthread_mutex_unlock(&plugin->lock);

    if (dropped)
    {
        /* keep the server paced even when we shed backlog */
        if (dropped->data)
            bb_rdpsnd_send_wave_confirm(plugin, dropped->timestamp, dropped->block_no);
        free(dropped->data);
        free(dropped);
        bb_rdpsnd_debug_log("rdpsnd_queue_overflow_dropped_oldest");
    }
}

static void bb_rdpsnd_enqueue_close_marker(BbRdpsndPlugin* plugin)
{
    BbSndWave* wave = (BbSndWave*)calloc(1, sizeof(BbSndWave));

    if (!wave)
        return;
    bb_rdpsnd_enqueue(plugin, wave);
}

static void bb_rdpsnd_thread_start(BbRdpsndPlugin* plugin)
{
    if (plugin->thread_started)
        return;

    plugin->stop_thread = false;
    if (pthread_create(&plugin->thread, NULL, bb_rdpsnd_thread_proc, plugin) == 0)
        plugin->thread_started = true;
    else
        bb_rdpsnd_debug_log("rdpsnd_thread_create_failed");
}

static void bb_rdpsnd_thread_stop(BbRdpsndPlugin* plugin)
{
    BbSndWave* wave;

    if (!plugin->thread_started)
        return;

    pthread_mutex_lock(&plugin->lock);
    plugin->stop_thread = true;
    pthread_cond_broadcast(&plugin->cond);
    pthread_mutex_unlock(&plugin->lock);

    pthread_join(plugin->thread, NULL);
    plugin->thread_started = false;

    wave = plugin->head;
    while (wave)
    {
        BbSndWave* next = wave->next;
        free(wave->data);
        free(wave);
        wave = next;
    }
    plugin->head = NULL;
    plugin->tail = NULL;
    plugin->queue_length = 0;
}

/* ------------------------------------------------------------------ */
/* protocol                                                           */

static void bb_rdpsnd_reset_protocol_state(BbRdpsndPlugin* plugin)
{
    plugin->format_count = 0;
    plugin->server_version = 0;
    plugin->expecting_wave = false;
    plugin->wave_total = 0;
}

static void bb_rdpsnd_process_server_formats(BbRdpsndPlugin* plugin, const BYTE* body,
                                             UINT32 length)
{
    UINT32 offset = 20;
    UINT16 server_format_count;
    UINT16 i;

    if (length < 20)
        return;

    /*
     * body points past the four-byte SNDPROLOG.  The fixed portion of
     * TS_SND_FORMATS therefore stores wNumberOfFormats at body + 14 and
     * wVersion at body + 17; using the full-PDU offsets here skips four
     * bytes into the first WAVEFORMATEX and makes every server advertise
     * zero usable formats.
     */
    server_format_count = bb_get_u16(body + 14);
    plugin->server_version = bb_get_u16(body + 17);

    if (plugin->format_count > 0)
    {
        /* renegotiation: indices change, so stop using the old device */
        bb_rdpsnd_enqueue_close_marker(plugin);
    }
    plugin->format_count = 0;
    plugin->expecting_wave = false;

    for (i = 0; i < server_format_count; i++)
    {
        UINT16 tag;
        UINT16 channels;
        UINT32 rate;
        UINT32 avg;
        UINT16 block_align;
        UINT16 bits;
        UINT16 cb_size;
        UINT32 format_bytes;

        if (offset + 18 > length)
            break;

        tag = bb_get_u16(body + offset);
        channels = bb_get_u16(body + offset + 2);
        rate = (UINT32)bb_get_u16(body + offset + 4) |
               ((UINT32)bb_get_u16(body + offset + 6) << 16);
        avg = (UINT32)bb_get_u16(body + offset + 8) |
              ((UINT32)bb_get_u16(body + offset + 10) << 16);
        block_align = bb_get_u16(body + offset + 12);
        bits = bb_get_u16(body + offset + 14);
        cb_size = bb_get_u16(body + offset + 16);
        format_bytes = 18u + cb_size;

        if (offset + format_bytes > length)
            break;

        if (tag == BB_WAVE_FORMAT_PCM &&
            (bits == 8 || bits == 16) &&
            channels >= 1 && channels <= 2 &&
            rate >= 8000 && rate <= 48000 &&
            format_bytes <= BB_RDPSND_MAX_FORMAT_BYTES &&
            plugin->format_count < BB_RDPSND_MAX_FORMATS)
        {
            BbSndFormat* dst = &plugin->formats[plugin->format_count];

            dst->tag = tag;
            dst->channels = channels;
            dst->samples_per_sec = rate;
            dst->avg_bytes_per_sec = avg ? avg : (rate * channels * (bits / 8u));
            dst->block_align = block_align;
            dst->bits_per_sample = bits;
            memcpy(dst->raw, body + offset, format_bytes);
            dst->raw_length = format_bytes;
            plugin->format_count++;
        }

        offset += format_bytes;
    }

    bb_rdpsnd_debug_log("rdpsnd_server_formats total=%u accepted=%u version=%u",
                        (unsigned int)server_format_count, plugin->format_count,
                        (unsigned int)plugin->server_version);
    bb_rdpsnd_send_client_formats(plugin);
}

static void bb_rdpsnd_enqueue_wave_data(BbRdpsndPlugin* plugin, UINT16 timestamp,
                                        UINT16 format_no, BYTE block_no,
                                        const BYTE* first4, const BYTE* rest,
                                        UINT32 rest_length, UINT32 total)
{
    BbSndWave* wave;

    if (total == 0 || format_no >= plugin->format_count)
        return;

    wave = (BbSndWave*)calloc(1, sizeof(BbSndWave));
    if (!wave)
        return;

    wave->data = (BYTE*)malloc(total);
    if (!wave->data)
    {
        free(wave);
        return;
    }

    if (first4)
    {
        UINT32 head_bytes = (total < 4u) ? total : 4u;
        UINT32 want = total - head_bytes;

        memcpy(wave->data, first4, head_bytes);
        if (want > rest_length)
            want = rest_length;
        if (want > 0)
            memcpy(wave->data + head_bytes, rest, want);
        wave->size = head_bytes + want;
    }
    else
    {
        UINT32 want = (rest_length < total) ? rest_length : total;

        memcpy(wave->data, rest, want);
        wave->size = want;
    }

    wave->timestamp = timestamp;
    wave->format_no = format_no;
    wave->block_no = block_no;
    bb_rdpsnd_enqueue(plugin, wave);
}

static void bb_rdpsnd_process_pdu(BbRdpsndPlugin* plugin, const BYTE* data, UINT32 length)
{
    BYTE msg_type;
    UINT16 body_size;
    const BYTE* body;
    UINT32 body_length;

    if (plugin->expecting_wave)
    {
        /* Wave PDU: 4 padding bytes then the rest of the wave data */
        plugin->expecting_wave = false;
        if (length >= 4)
            bb_rdpsnd_enqueue_wave_data(plugin, plugin->wave_timestamp,
                                        plugin->wave_format_no, plugin->wave_block_no,
                                        plugin->wave_first4, data + 4, length - 4,
                                        plugin->wave_total);
        return;
    }

    if (length < 4)
        return;

    msg_type = data[0];
    body_size = bb_get_u16(data + 2);
    body = data + 4;
    body_length = length - 4;
    if (body_length > body_size)
        body_length = body_size;

    bb_rdpsnd_debug_log("rdpsnd_pdu type=0x%02x body_size=%u length=%u",
                        (unsigned int)msg_type, (unsigned int)body_size,
                        (unsigned int)length);

    switch (msg_type)
    {
        case BB_SNDC_FORMATS:
            bb_rdpsnd_process_server_formats(plugin, body, body_length);
            break;

        case BB_SNDC_TRAINING:
            if (body_length >= 4)
                bb_rdpsnd_send_training_confirm(plugin, bb_get_u16(body),
                                                bb_get_u16(body + 2));
            break;

        case BB_SNDC_WAVE:
            if (body_length >= 12 && body_size >= 12)
            {
                plugin->wave_timestamp = bb_get_u16(body);
                plugin->wave_format_no = bb_get_u16(body + 2);
                plugin->wave_block_no = body[4];
                memcpy(plugin->wave_first4, body + 8, 4);
                plugin->wave_total = (UINT32)body_size - 8u;
                if (plugin->wave_total <= 4)
                {
                    bb_rdpsnd_enqueue_wave_data(plugin, plugin->wave_timestamp,
                                                plugin->wave_format_no,
                                                plugin->wave_block_no,
                                                plugin->wave_first4, NULL, 0,
                                                plugin->wave_total);
                }
                else
                {
                    plugin->expecting_wave = true;
                }
            }
            break;

        case BB_SNDC_WAVE2:
            if (body_length >= 12)
            {
                bb_rdpsnd_enqueue_wave_data(plugin, bb_get_u16(body),
                                            bb_get_u16(body + 2), body[4], NULL,
                                            body + 12, body_length - 12,
                                            body_length - 12);
            }
            break;

        case BB_SNDC_CLOSE:
            bb_rdpsnd_debug_log("rdpsnd_server_close");
            plugin->expecting_wave = false;
            bb_rdpsnd_enqueue_close_marker(plugin);
            break;

        case BB_SNDC_SETVOLUME:
        case BB_SNDC_SETPITCH:
            break;

        default:
            bb_rdpsnd_debug_log("rdpsnd_pdu_ignored type=0x%02x body_size=%u",
                                (unsigned int)msg_type, (unsigned int)body_size);
            break;
    }
}

/* ------------------------------------------------------------------ */
/* SVC plumbing                                                       */

static void bb_rdpsnd_recv_reset(BbRdpsndPlugin* plugin)
{
    plugin->recv_length = 0;
    plugin->recv_total = 0;
}

static void bb_rdpsnd_handle_data(BbRdpsndPlugin* plugin, const BYTE* data,
                                  UINT32 data_length, UINT32 total_length,
                                  UINT32 data_flags)
{
    if (data_flags & CHANNEL_FLAG_FIRST)
    {
        if (total_length > BB_RDPSND_MAX_PDU_SIZE)
        {
            bb_rdpsnd_debug_log("rdpsnd_pdu_too_large total=%u",
                                (unsigned int)total_length);
            bb_rdpsnd_recv_reset(plugin);
            return;
        }
        if (total_length > plugin->recv_capacity)
        {
            BYTE* grown = (BYTE*)realloc(plugin->recv_buffer, total_length);

            if (!grown)
            {
                bb_rdpsnd_recv_reset(plugin);
                return;
            }
            plugin->recv_buffer = grown;
            plugin->recv_capacity = total_length;
        }
        plugin->recv_length = 0;
        plugin->recv_total = total_length;
    }

    if (plugin->recv_total == 0 || !plugin->recv_buffer)
        return;

    if (plugin->recv_length + data_length > plugin->recv_total)
    {
        bb_rdpsnd_debug_log("rdpsnd_pdu_overflow length=%u total=%u",
                            (unsigned int)(plugin->recv_length + data_length),
                            (unsigned int)plugin->recv_total);
        bb_rdpsnd_recv_reset(plugin);
        return;
    }

    memcpy(plugin->recv_buffer + plugin->recv_length, data, data_length);
    plugin->recv_length += data_length;

    if (data_flags & CHANNEL_FLAG_LAST)
    {
        bb_rdpsnd_process_pdu(plugin, plugin->recv_buffer, plugin->recv_length);
        bb_rdpsnd_recv_reset(plugin);
    }
}

static VOID VCAPITYPE bb_rdpsnd_open_event(LPVOID lpUserParam, DWORD openHandle,
                                           UINT event, LPVOID pData, UINT32 dataLength,
                                           UINT32 totalLength, UINT32 dataFlags)
{
    BbRdpsndPlugin* plugin = (BbRdpsndPlugin*)lpUserParam;
    static unsigned int event_log_counter = 0;

    if (event_log_counter < 64 || (event_log_counter % 32u) == 0)
    {
        bb_rdpsnd_debug_log("rdpsnd_open_event n=%u event=%u handle=%u len=%u total=%u flags=0x%x",
                            event_log_counter, event, (unsigned int)openHandle,
                            (unsigned int)dataLength, (unsigned int)totalLength,
                            (unsigned int)dataFlags);
    }
    event_log_counter++;

    if (!plugin || plugin->open_handle != openHandle)
    {
        bb_rdpsnd_debug_log("rdpsnd_open_event_mismatch plugin=%p expected=%u got=%u",
                            (void*)plugin,
                            plugin ? (unsigned int)plugin->open_handle : 0u,
                            (unsigned int)openHandle);
        return;
    }

    switch (event)
    {
        case CHANNEL_EVENT_DATA_RECEIVED:
            if (pData && dataLength > 0)
                bb_rdpsnd_handle_data(plugin, (const BYTE*)pData, dataLength,
                                      totalLength, dataFlags);
            break;

        case CHANNEL_EVENT_WRITE_COMPLETE:
        case CHANNEL_EVENT_WRITE_CANCELLED:
            free(pData);
            break;

        default:
            break;
    }
}

static void bb_rdpsnd_free(BbRdpsndPlugin* plugin)
{
    if (!plugin)
        return;

    bb_rdpsnd_thread_stop(plugin);
    pthread_mutex_destroy(&plugin->lock);
    pthread_cond_destroy(&plugin->cond);
    free(plugin->recv_buffer);
    free(plugin);
}

/* ------------------------------------------------------------------ */
/* AUDIO_PLAYBACK_DVC transport                                       */

static UINT bb_rdpsnd_dvc_on_open(IWTSVirtualChannelCallback* callback_iface)
{
    BbRdpsndDvcChannelCallback* callback =
        (BbRdpsndDvcChannelCallback*)callback_iface;
    BbRdpsndPlugin* protocol;

    if (!callback || !callback->owner || !callback->owner->protocol)
        return ERROR_INVALID_PARAMETER;

    protocol = callback->owner->protocol;
    protocol->dynamic = true;
    protocol->dvc_channel = callback->channel;
    protocol->channel_open = true;
    bb_rdpsnd_reset_protocol_state(protocol);
    bb_rdpsnd_thread_start(protocol);
    bb_rdpsnd_debug_log("rdpsnd_dvc_open channel=%p", (void*)callback->channel);
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_on_data_received(IWTSVirtualChannelCallback* callback_iface,
                                            wStream* data)
{
    BbRdpsndDvcChannelCallback* callback =
        (BbRdpsndDvcChannelCallback*)callback_iface;
    size_t length;

    if (!callback || !callback->owner || !callback->owner->protocol || !data)
        return ERROR_INVALID_PARAMETER;

    length = Stream_GetRemainingLength(data);
    if (length > UINT32_MAX)
        return ERROR_BAD_LENGTH;

    bb_rdpsnd_debug_log("rdpsnd_dvc_data length=%u", (unsigned int)length);
    if (length > 0)
    {
        bb_rdpsnd_handle_data(callback->owner->protocol,
                              (const BYTE*)Stream_Pointer(data),
                              (UINT32)length, (UINT32)length,
                              CHANNEL_FLAG_FIRST | CHANNEL_FLAG_LAST);
    }
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_on_close(IWTSVirtualChannelCallback* callback_iface)
{
    BbRdpsndDvcChannelCallback* callback =
        (BbRdpsndDvcChannelCallback*)callback_iface;
    BbRdpsndDvcPlugin* owner;

    if (!callback)
        return ERROR_INVALID_PARAMETER;

    owner = callback->owner;
    if (owner && owner->protocol)
    {
        bb_rdpsnd_thread_stop(owner->protocol);
        owner->protocol->channel_open = false;
        owner->protocol->dvc_channel = NULL;
        bb_rdpsnd_recv_reset(owner->protocol);
    }
    if (owner && owner->channel_callback == callback)
        owner->channel_callback = NULL;

    bb_rdpsnd_debug_log("rdpsnd_dvc_close");
    free(callback);
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_on_new_channel(IWTSListenerCallback* listener_iface,
                                         IWTSVirtualChannel* channel, BYTE* data,
                                         BOOL* accept,
                                         IWTSVirtualChannelCallback** callback_iface)
{
    BbRdpsndDvcListenerCallback* listener =
        (BbRdpsndDvcListenerCallback*)listener_iface;
    BbRdpsndDvcChannelCallback* callback;

    (void)data;

    if (!listener || !listener->owner || !channel || !accept || !callback_iface)
        return ERROR_INVALID_PARAMETER;
    if (listener->owner->channel_callback)
        return ERROR_ALREADY_EXISTS;

    callback = (BbRdpsndDvcChannelCallback*)calloc(1, sizeof(*callback));
    if (!callback)
        return CHANNEL_RC_NO_MEMORY;

    callback->iface.OnOpen = bb_rdpsnd_dvc_on_open;
    callback->iface.OnDataReceived = bb_rdpsnd_dvc_on_data_received;
    callback->iface.OnClose = bb_rdpsnd_dvc_on_close;
    callback->owner = listener->owner;
    callback->channel = channel;
    listener->owner->channel_callback = callback;
    *accept = TRUE;
    *callback_iface = &callback->iface;
    bb_rdpsnd_debug_log("rdpsnd_dvc_accept channel=%p", (void*)channel);
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_initialize(IWTSPlugin* plugin_iface,
                                     IWTSVirtualChannelManager* manager)
{
    BbRdpsndDvcPlugin* plugin = (BbRdpsndDvcPlugin*)plugin_iface;
    UINT rc;

    if (!plugin || !manager || !manager->CreateListener)
        return ERROR_INVALID_PARAMETER;

    plugin->listener_callback =
        (BbRdpsndDvcListenerCallback*)calloc(1, sizeof(*plugin->listener_callback));
    if (!plugin->listener_callback)
        return CHANNEL_RC_NO_MEMORY;

    plugin->manager = manager;
    plugin->listener_callback->iface.OnNewChannelConnection =
        bb_rdpsnd_dvc_on_new_channel;
    plugin->listener_callback->owner = plugin;
    rc = manager->CreateListener(manager, RDPSND_DVC_CHANNEL_NAME, 0,
                                 &plugin->listener_callback->iface,
                                 &plugin->listener);
    if (rc != CHANNEL_RC_OK)
    {
        free(plugin->listener_callback);
        plugin->listener_callback = NULL;
        bb_rdpsnd_debug_log("rdpsnd_dvc_listener_failed rc=%u", (unsigned int)rc);
        return rc;
    }

    bb_rdpsnd_debug_log("rdpsnd_dvc_listener_ready name=\"%s\"",
                        RDPSND_DVC_CHANNEL_NAME);
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_connected(IWTSPlugin* plugin_iface)
{
    (void)plugin_iface;
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_disconnected(IWTSPlugin* plugin_iface,
                                       DWORD disconnect_code)
{
    BbRdpsndDvcPlugin* plugin = (BbRdpsndDvcPlugin*)plugin_iface;

    (void)disconnect_code;
    if (plugin && plugin->protocol)
    {
        bb_rdpsnd_thread_stop(plugin->protocol);
        plugin->protocol->channel_open = false;
        plugin->protocol->dvc_channel = NULL;
        bb_rdpsnd_recv_reset(plugin->protocol);
    }
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_attached(IWTSPlugin* plugin_iface)
{
    (void)plugin_iface;
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_detached(IWTSPlugin* plugin_iface)
{
    (void)plugin_iface;
    return CHANNEL_RC_OK;
}

static UINT bb_rdpsnd_dvc_terminated(IWTSPlugin* plugin_iface)
{
    BbRdpsndDvcPlugin* plugin = (BbRdpsndDvcPlugin*)plugin_iface;

    if (!plugin)
        return CHANNEL_RC_OK;

    if (plugin->manager && plugin->listener && plugin->manager->DestroyListener)
        plugin->manager->DestroyListener(plugin->manager, plugin->listener);
    free(plugin->channel_callback);
    free(plugin->listener_callback);
    bb_rdpsnd_free(plugin->protocol);
    bb_rdpsnd_debug_log("rdpsnd_dvc_terminated");
    free(plugin);
    return CHANNEL_RC_OK;
}

static UINT VCAPITYPE bb_rdpsnd_dvc_plugin_entry(IDRDYNVC_ENTRY_POINTS* entry_points)
{
    BbRdpsndDvcPlugin* plugin;
    UINT rc;

    if (!entry_points || !entry_points->RegisterPlugin || !entry_points->GetPlugin)
        return ERROR_INVALID_PARAMETER;
    if (entry_points->GetPlugin(entry_points, BB_RDPSND_DVC_PLUGIN_NAME))
        return CHANNEL_RC_OK;

    plugin = (BbRdpsndDvcPlugin*)calloc(1, sizeof(*plugin));
    if (!plugin)
        return CHANNEL_RC_NO_MEMORY;
    plugin->protocol = bb_rdpsnd_alloc_protocol();
    if (!plugin->protocol)
    {
        free(plugin);
        return CHANNEL_RC_NO_MEMORY;
    }

    plugin->protocol->dynamic = true;
    plugin->iface.Initialize = bb_rdpsnd_dvc_initialize;
    plugin->iface.Connected = bb_rdpsnd_dvc_connected;
    plugin->iface.Disconnected = bb_rdpsnd_dvc_disconnected;
    plugin->iface.Terminated = bb_rdpsnd_dvc_terminated;
    plugin->iface.Attached = bb_rdpsnd_dvc_attached;
    plugin->iface.Detached = bb_rdpsnd_dvc_detached;
    rc = entry_points->RegisterPlugin(entry_points, BB_RDPSND_DVC_PLUGIN_NAME,
                                      &plugin->iface);
    if (rc != CHANNEL_RC_OK)
    {
        bb_rdpsnd_free(plugin->protocol);
        free(plugin);
        bb_rdpsnd_debug_log("rdpsnd_dvc_register_failed rc=%u", (unsigned int)rc);
        return rc;
    }

    bb_rdpsnd_debug_log("rdpsnd_dvc_registered plugin=\"%s\"",
                        BB_RDPSND_DVC_PLUGIN_NAME);
    return CHANNEL_RC_OK;
}

PVIRTUALCHANNELENTRY bb_rdpsnd_addin_provider(LPCSTR name, LPCSTR subsystem,
                                              LPCSTR type, DWORD flags)
{
    if (name && strcmp(name, BB_RDPSND_DVC_PLUGIN_NAME) == 0 &&
        (flags & FREERDP_ADDIN_CHANNEL_DYNAMIC))
    {
        return (PVIRTUALCHANNELENTRY)bb_rdpsnd_dvc_plugin_entry;
    }

    return freerdp_channels_load_static_addin_entry(name, subsystem, type, flags);
}

static VOID VCAPITYPE bb_rdpsnd_init_event(LPVOID lpUserParam, LPVOID pInitHandle,
                                           UINT event, LPVOID pData, UINT dataLength)
{
    BbRdpsndPlugin* plugin = (BbRdpsndPlugin*)lpUserParam;

    (void)pData;
    (void)dataLength;

    bb_rdpsnd_debug_log("rdpsnd_init_event event=%u", event);

    if (!plugin || plugin->init_handle != pInitHandle)
    {
        bb_rdpsnd_debug_log("rdpsnd_init_event_mismatch plugin=%p", (void*)plugin);
        return;
    }

    switch (event)
    {
        case CHANNEL_EVENT_CONNECTED:
        {
            char channel_name[8];
            UINT rc;

            strncpy(channel_name, RDPSND_CHANNEL_NAME, sizeof(channel_name));
            channel_name[sizeof(channel_name) - 1] = '\0';
            rc = plugin->entry_points.pVirtualChannelOpenEx(pInitHandle,
                                                            &plugin->open_handle,
                                                            channel_name,
                                                            bb_rdpsnd_open_event);
            if (rc != CHANNEL_RC_OK)
            {
                bb_rdpsnd_debug_log("rdpsnd_open_failed rc=%u", (unsigned int)rc);
                break;
            }

            plugin->channel_open = true;
            bb_rdpsnd_reset_protocol_state(plugin);
            bb_rdpsnd_thread_start(plugin);
            bb_rdpsnd_debug_log("rdpsnd_channel_connected open_handle=%u",
                                (unsigned int)plugin->open_handle);
            break;
        }

        case CHANNEL_EVENT_DISCONNECTED:
            bb_rdpsnd_thread_stop(plugin);
            if (plugin->channel_open)
            {
                plugin->entry_points.pVirtualChannelCloseEx(pInitHandle,
                                                            plugin->open_handle);
                plugin->channel_open = false;
            }
            bb_rdpsnd_recv_reset(plugin);
            bb_rdpsnd_debug_log("rdpsnd_channel_disconnected");
            break;

        case CHANNEL_EVENT_TERMINATED:
            bb_rdpsnd_debug_log("rdpsnd_channel_terminated");
            bb_rdpsnd_free(plugin);
            break;

        default:
            break;
    }
}

static BOOL VCAPITYPE bb_rdpsnd_entry_ex(PCHANNEL_ENTRY_POINTS_EX pEntryPoints,
                                         PVOID pInitHandle)
{
    CHANNEL_ENTRY_POINTS_FREERDP_EX* entry_points =
        (CHANNEL_ENTRY_POINTS_FREERDP_EX*)pEntryPoints;
    BbRdpsndPlugin* plugin;
    CHANNEL_DEF channel_def;
    UINT rc;

    if (!entry_points ||
        entry_points->cbSize < sizeof(CHANNEL_ENTRY_POINTS_FREERDP_EX) ||
        entry_points->MagicNumber != FREERDP_CHANNEL_MAGIC_NUMBER)
        return FALSE;

    plugin = bb_rdpsnd_alloc_protocol();
    if (!plugin)
        return FALSE;

    plugin->entry_points = *entry_points;
    plugin->init_handle = pInitHandle;

    memset(&channel_def, 0, sizeof(channel_def));
    strncpy(channel_def.name, RDPSND_CHANNEL_NAME, CHANNEL_NAME_LEN);
    channel_def.options = CHANNEL_OPTION_INITIALIZED | CHANNEL_OPTION_ENCRYPT_RDP;

    rc = entry_points->pVirtualChannelInitEx(plugin, NULL, pInitHandle, &channel_def, 1,
                                             VIRTUAL_CHANNEL_VERSION_WIN2000,
                                             bb_rdpsnd_init_event);
    if (rc != CHANNEL_RC_OK)
    {
        bb_rdpsnd_debug_log("rdpsnd_init_failed rc=%u", (unsigned int)rc);
        bb_rdpsnd_free(plugin);
        return FALSE;
    }

    bb_rdpsnd_debug_log("rdpsnd_channel_registered");
    return TRUE;
}

BOOL bb_rdpsnd_channel_load(rdpChannels* channels, rdpSettings* settings)
{
    int rc;

    if (!channels || !settings)
        return FALSE;

    rc = freerdp_channels_client_load_ex(channels, settings,
                                         (PVIRTUALCHANNELENTRYEX)bb_rdpsnd_entry_ex,
                                         settings);
    bb_rdpsnd_debug_log("rdpsnd_channel_load rc=%d", rc);
    return rc == 0 ? TRUE : FALSE;
}

#endif /* WITH_FREERDP */
