#include "rdp_client.h"
#include "rdpsnd_channel.h"

#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef WITH_FREERDP
#include <freerdp/config.h>
#include <freerdp/constants.h>
#include <freerdp/addin.h>
#include <freerdp/error.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/input.h>
#include <freerdp/locale/keyboard.h>
#include <freerdp/settings.h>
#if defined(WITH_CLIENT_CHANNELS) && defined(CHANNEL_RAIL_CLIENT)
#include <freerdp/client.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client/rail.h>
#include <freerdp/event.h>
#include <freerdp/rail.h>
#include <freerdp/window.h>
#define BB_HAS_RAIL_CLIENT 1
#else
#define BB_HAS_RAIL_CLIENT 0
#endif
#if defined(WITH_CLIENT_CHANNELS) && defined(CHANNEL_RDPDR_CLIENT)
#include <freerdp/channels/rdpdr.h>
#define BB_HAS_RDPDR_CLIENT 1
#else
#define BB_HAS_RDPDR_CLIENT 0
#endif
#if defined(WITH_CLIENT_CHANNELS) && defined(CHANNEL_DRDYNVC_CLIENT) && \
    defined(CHANNEL_RDPGFX_CLIENT)
#include <freerdp/channels/drdynvc.h>
#include <freerdp/channels/rdpgfx.h>
#include <freerdp/client/rdpgfx.h>
#include <freerdp/codec/color.h>
#include <freerdp/gdi/gfx.h>
#define BB_HAS_RDPGFX_CLIENT 1
#else
#define BB_HAS_RDPGFX_CLIENT 0
#endif
#include <winpr/crt.h>
#include <winpr/synch.h>
#include <winpr/wlog.h>
#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
#include <openssl/err.h>
#endif
#endif

#ifdef WITH_FREERDP
#define RDP_INPUT_QUEUE_CAPACITY 256u
#define RDP_FRAME_MAX_DIMENSION 1920u
#define RDP_FRAME_MAX_PIXELS (1920u * 1080u)
#define RDP_TCP_CONNECT_TIMEOUT_MS 10000u
#define RDP_TCP_ACK_TIMEOUT_MS 9000u
#define RDP_TCP_DIAG_TIMEOUT_MS 3000u
#define RDP_TLS12_VERSION_COMPAT 0x0303u
#define RDP_COMPAT_TLS_CIPHERS \
    "ECDHE-RSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-SHA384:" \
    "ECDHE-RSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-SHA256:" \
    "AES256-GCM-SHA384:AES128-GCM-SHA256:AES256-SHA256:AES128-SHA256:" \
    "DEFAULT:HIGH:MEDIUM:!aNULL:!eNULL:!EXPORT"
#define RDP_REMOTEAPP_DEFAULT_ALTERNATE_SHELL "rdpinit.exe"
#define RDP_REMOTEAPP_SUPPORT_FLAGS \
    (RAIL_LEVEL_SUPPORTED | RAIL_LEVEL_SHELL_INTEGRATION_SUPPORTED | \
     RAIL_LEVEL_HIDE_MINIMIZED_APPS_SUPPORTED | RAIL_LEVEL_WINDOW_CLOAKING_SUPPORTED | \
     RAIL_LEVEL_HANDSHAKE_EX_SUPPORTED)
#define RDP_REMOTEAPP_EXEC_RETRY_FAST_MAX 30u
#define RDP_REMOTEAPP_EXEC_RETRY_MAX 45u
#define RDP_REMOTEAPP_EXEC_ACTIVE_HANDOFF_MAX 24u
#define RDP_REMOTEAPP_EXEC_RETRY_DELAY_MS 1000u
#define RDP_REMOTEAPP_EXEC_RETRY_SLOW_DELAY_MS 5000u
#define RDP_REMOTEAPP_SURFACE_MIN_WIDTH 240u
#define RDP_REMOTEAPP_SURFACE_MIN_HEIGHT 120u
#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
#define RDP_DEBUG_LOG_DIR "/accounts/1000/shared/misc/BB10RDP"
#define RDP_DEBUG_APP_LOG_FILE RDP_DEBUG_LOG_DIR "/BB10RDP-rdp-debug.log"
#define RDP_DEBUG_SANDBOX_LOG_DIR "logs"
#define RDP_DEBUG_SANDBOX_APP_LOG_FILE RDP_DEBUG_SANDBOX_LOG_DIR "/BB10RDP-rdp-debug.log"
#define RDP_DEBUG_WLOG_FILE "BB10RDP-freerdp-wlog.log"
#endif

typedef enum RdpInputType
{
    RDP_INPUT_MOUSE = 0,
    RDP_INPUT_UNICODE,
    RDP_INPUT_SCANCODE
} RdpInputType;

typedef struct RdpInputEvent
{
    RdpInputType type;
    UINT16 flags;
    UINT16 x;
    UINT16 y;
    UINT16 code;
    BOOL extended;
    BOOL pressed;
} RdpInputEvent;
#endif

struct RdpClient
{
    pthread_mutex_t mutex;
#ifdef WITH_FREERDP
    pthread_mutex_t instance_mutex;
#endif
    pthread_t thread;
    bool thread_started;
    bool thread_exited;
    bool stop_requested;
    RdpClientState state;
    RdpClientConfig config;
    char status[256];

    unsigned char* frame;
    size_t frame_size;
    int frame_width;
    int frame_height;
    int frame_stride;
    unsigned int frame_generation;

#ifdef WITH_FREERDP
    freerdp* instance;
    HANDLE input_event;
    RdpInputEvent input_queue[RDP_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_tail;
    size_t input_count;
#endif
};

#ifdef WITH_FREERDP
typedef struct BbRdpContext
{
    rdpContext context;
    RdpClient* client;
#if BB_HAS_RAIL_CLIENT
    RailClientContext* rail;
    BOOL rail_exec_sent;
    BOOL rail_arc_completed;
    BOOL rail_surface_fallback_ready;
    BOOL rail_session_selection_seen;
    BOOL rail_session_selection_blocked;
    BOOL rail_active_session_handoff_seen;
    UINT32 rail_exec_retry_count;
    BOOL rail_exec_retry_pending;
    uint64_t rail_exec_retry_after_ms;
    BOOL rail_primary_surface_selected;
    UINT32 rail_primary_surface_id;
    uint64_t rail_primary_window_id;
    uint64_t rail_primary_surface_score;
    UINT32 rail_primary_visible_width;
    UINT32 rail_primary_visible_height;
    uint64_t rail_preferred_window_id;
    UINT32 rail_preferred_window_width;
    UINT32 rail_preferred_window_height;
    UINT32 rail_non_primary_filter_count;
#endif
} BbRdpContext;
#endif

#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
static pthread_mutex_t g_debug_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool g_debug_logging_configured = false;

static void debug_logging_configure_locked(void)
{
    int mkdir_rc;
    int sandbox_mkdir_rc;

    if (g_debug_logging_configured)
        return;

    errno = 0;
    mkdir_rc = mkdir(RDP_DEBUG_LOG_DIR, 0777);
    if (mkdir_rc == 0 || errno == EEXIST)
        chmod(RDP_DEBUG_LOG_DIR, 0777);

    errno = 0;
    sandbox_mkdir_rc = mkdir(RDP_DEBUG_SANDBOX_LOG_DIR, 0777);
    if (sandbox_mkdir_rc == 0 || errno == EEXIST)
        chmod(RDP_DEBUG_SANDBOX_LOG_DIR, 0777);

    setenv("WLOG_APPENDER", "FILE", 1);
    setenv("WLOG_LEVEL", "TRACE", 1);
    setenv("WLOG_FILEAPPENDER_OUTPUT_FILE_PATH", RDP_DEBUG_SANDBOX_LOG_DIR, 1);
    setenv("WLOG_FILEAPPENDER_OUTPUT_FILE_NAME", RDP_DEBUG_WLOG_FILE, 1);
    setenv("WLOG_PREFIX", "[%lv:%mn:%fl:%fn:%ln] ", 1);

    g_debug_logging_configured = true;
}

static void debug_log_write_line(const char* path, const char* timestamp,
                                 const char* message)
{
    FILE* fp;

    if (!path || !timestamp || !message)
        return;

    fp = fopen(path, "a");
    if (!fp)
        return;

    fprintf(fp, "%s %s\n", timestamp, message);
    fclose(fp);
}

static void debug_log_printf(const char* fmt, ...)
{
    time_t now;
    struct tm* tm_info;
    char timestamp[32];
    char message[2048];
    va_list ap;

    pthread_mutex_lock(&g_debug_log_mutex);
    debug_logging_configure_locked();

    now = time(NULL);
    tm_info = localtime(&now);
    if (tm_info)
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
    else
        snprintf(timestamp, sizeof(timestamp), "time-unavailable");

    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    debug_log_write_line(RDP_DEBUG_APP_LOG_FILE, timestamp, message);
    debug_log_write_line(RDP_DEBUG_SANDBOX_APP_LOG_FILE, timestamp, message);

    pthread_mutex_unlock(&g_debug_log_mutex);
}

static void debug_logging_configure(void)
{
    wLog* root;

    pthread_mutex_lock(&g_debug_log_mutex);
    debug_logging_configure_locked();
    pthread_mutex_unlock(&g_debug_log_mutex);

    root = WLog_GetRoot();
    if (root)
    {
        WLog_SetLogAppenderType(root, WLOG_APPENDER_FILE);
        WLog_SetStringLogLevel(root, "TRACE");
    }

    debug_log_printf("debug logging enabled: app=%s sandbox_app=%s wlog=%s/%s",
                     RDP_DEBUG_APP_LOG_FILE, RDP_DEBUG_SANDBOX_APP_LOG_FILE,
                     RDP_DEBUG_SANDBOX_LOG_DIR, RDP_DEBUG_WLOG_FILE);
}

static void debug_log_openssl_errors(void)
{
    unsigned long error;
    bool any = false;

    while ((error = ERR_get_error()) != 0)
    {
        char text[256];
        ERR_error_string_n(error, text, sizeof(text));
        debug_log_printf("openssl_error_queue: %s", text);
        any = true;
    }

    if (!any)
        debug_log_printf("openssl_error_queue: empty");
}
#else
#define debug_logging_configure() ((void)0)
#define debug_log_printf(...) ((void)0)
#define debug_log_openssl_errors() ((void)0)
#endif

void bb_rdpsnd_debug_log(const char* fmt, ...)
{
#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
    va_list ap;
    char message[512];

    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    debug_log_printf("%s", message);
#else
    (void)fmt;
#endif
}

static void secure_zero_memory(void* ptr, size_t size)
{
    volatile unsigned char* bytes = (volatile unsigned char*)ptr;

    while (size--)
        *bytes++ = 0;
}

void rdp_client_config_clear(RdpClientConfig* config)
{
    if (config)
        secure_zero_memory(config, sizeof(*config));
}

static void clear_client_config(RdpClient* client)
{
    if (!client)
        return;

    pthread_mutex_lock(&client->mutex);
    rdp_client_config_clear(&client->config);
    pthread_mutex_unlock(&client->mutex);
}

static RdpClientState set_client_status_impl(RdpClient* client, bool set_state,
                                             RdpClientState state,
                                             const char* fmt, va_list ap)
{
    char text[256];
    RdpClientState result;

    vsnprintf(text, sizeof(text), fmt, ap);

    pthread_mutex_lock(&client->mutex);
    if (set_state)
        client->state = state;
    result = client->state;
    snprintf(client->status, sizeof(client->status), "%s", text);
    pthread_mutex_unlock(&client->mutex);

    debug_log_printf("status state=%d text=\"%s\"", (int)result, text);
    return result;
}

static void set_client_status(RdpClient* client, RdpClientState state, const char* fmt, ...)
{
    va_list ap;

    if (!client)
        return;

    va_start(ap, fmt);
    (void)set_client_status_impl(client, true, state, fmt, ap);
    va_end(ap);
}

static RdpClientState set_client_status_text(RdpClient* client, const char* fmt, ...)
{
    va_list ap;
    RdpClientState state;

    if (!client)
        return RDP_CLIENT_STATE_FAILED;

    va_start(ap, fmt);
    state = set_client_status_impl(client, false, RDP_CLIENT_STATE_IDLE, fmt, ap);
    va_end(ap);
    return state;
}

static void clear_frame_locked(RdpClient* client)
{
    free(client->frame);
    client->frame = NULL;
    client->frame_size = 0;
    client->frame_width = 0;
    client->frame_height = 0;
    client->frame_stride = 0;
    client->frame_generation++;
}

#ifdef WITH_FREERDP
static const char* tcp_diag_errno_name(int error)
{
    switch (error)
    {
        case 0:
            return "OK";
        case EACCES:
            return "EACCES";
        case EADDRINUSE:
            return "EADDRINUSE";
        case EADDRNOTAVAIL:
            return "EADDRNOTAVAIL";
        case EAFNOSUPPORT:
            return "EAFNOSUPPORT";
        case ECONNREFUSED:
            return "ECONNREFUSED";
        case ECONNRESET:
            return "ECONNRESET";
        case EHOSTDOWN:
            return "EHOSTDOWN";
        case EHOSTUNREACH:
            return "EHOSTUNREACH";
        case EINPROGRESS:
            return "EINPROGRESS";
        case ENETDOWN:
            return "ENETDOWN";
        case ENETUNREACH:
            return "ENETUNREACH";
        case ETIMEDOUT:
            return "ETIMEDOUT";
        default:
            return "UNKNOWN";
    }
}

static const char* tcp_diag_error_text(int error, char* buffer, size_t buffer_size)
{
    const char* text;
    const char* name;

    if (error == 0)
        return "none";

    name = tcp_diag_errno_name(error);
    text = strerror(error);
    if (!text)
        text = "unknown error";

    snprintf(buffer, buffer_size, "%s/%s", name, text);
    return buffer;
}

#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
static const char* tcp_diag_family_name(int family)
{
    switch (family)
    {
        case AF_INET:
            return "AF_INET";
        case AF_INET6:
            return "AF_INET6";
        default:
            return "AF_OTHER";
    }
}

static void tcp_diag_log_interfaces(void)
{
    struct ifaddrs* ifaddr = NULL;
    struct ifaddrs* item;
    unsigned int count = 0;

    errno = 0;
    if (getifaddrs(&ifaddr) != 0)
    {
        char error_buffer[128];
        debug_log_printf("tcp_diag_interfaces_failed errno=%d text=\"%s\"",
                         errno, tcp_diag_error_text(errno, error_buffer,
                                                    sizeof(error_buffer)));
        return;
    }

    for (item = ifaddr; item; item = item->ifa_next)
    {
        char address[NI_MAXHOST] = "";
        char netmask[NI_MAXHOST] = "";
        int rc;

        if (!item->ifa_addr)
            continue;
        if (item->ifa_addr->sa_family != AF_INET &&
            item->ifa_addr->sa_family != AF_INET6)
            continue;

        rc = getnameinfo(item->ifa_addr,
                         item->ifa_addr->sa_family == AF_INET ?
                             (socklen_t)sizeof(struct sockaddr_in) :
                             (socklen_t)sizeof(struct sockaddr_in6),
                         address, sizeof(address), NULL, 0, NI_NUMERICHOST);
        if (rc != 0)
            snprintf(address, sizeof(address), "unprintable");

        if (item->ifa_netmask)
        {
            rc = getnameinfo(item->ifa_netmask,
                             item->ifa_netmask->sa_family == AF_INET ?
                                 (socklen_t)sizeof(struct sockaddr_in) :
                                 (socklen_t)sizeof(struct sockaddr_in6),
                             netmask, sizeof(netmask), NULL, 0, NI_NUMERICHOST);
            if (rc != 0)
                snprintf(netmask, sizeof(netmask), "unprintable");
        }

        debug_log_printf("tcp_diag_interface index=%u name=\"%s\" family=%s "
                         "flags=0x%08x address=\"%s\" netmask=\"%s\" up=%s running=%s loopback=%s",
                         count, item->ifa_name ? item->ifa_name : "",
                         tcp_diag_family_name(item->ifa_addr->sa_family),
                         (unsigned int)item->ifa_flags, address, netmask,
                         (item->ifa_flags & IFF_UP) ? "true" : "false",
                         (item->ifa_flags & IFF_RUNNING) ? "true" : "false",
                         (item->ifa_flags & IFF_LOOPBACK) ? "true" : "false");
        count++;
    }

    debug_log_printf("tcp_diag_interface_count=%u", count);
    freeifaddrs(ifaddr);
}
#else
#define tcp_diag_log_interfaces() ((void)0)
#endif

static void tcp_diag_endpoint_text(const struct addrinfo* addr,
                                   char* host, size_t host_size,
                                   char* service, size_t service_size)
{
    int rc;

    if (!addr || !addr->ai_addr)
    {
        snprintf(host, host_size, "unknown");
        snprintf(service, service_size, "unknown");
        return;
    }

    rc = getnameinfo(addr->ai_addr, (socklen_t)addr->ai_addrlen,
                     host, (socklen_t)host_size,
                     service, (socklen_t)service_size,
                     NI_NUMERICHOST | NI_NUMERICSERV);
    if (rc != 0)
    {
        snprintf(host, host_size, "unprintable");
        snprintf(service, service_size, "unprintable");
    }
}

static void tcp_diag_append_text(char* text, size_t text_size,
                                 const char* suffix)
{
    size_t used;

    if (!text || text_size == 0 || !suffix || !suffix[0])
        return;

    used = strlen(text);
    if (used >= text_size - 1)
        return;

    snprintf(text + used, text_size - used, "%s", suffix);
}

static void tcp_diag_append_local_ipv4(char* text, size_t text_size,
                                       const char* if_name,
                                       const char* address)
{
    char item[64];

    if (!text || text_size == 0 || !address || !address[0])
        return;

    snprintf(item, sizeof(item), "%s%s=%s", text[0] ? ", " : "",
             if_name && if_name[0] ? if_name : "if", address);
    tcp_diag_append_text(text, text_size, item);
}

static void tcp_diag_build_ipv4_subnet_hint(const char* host,
                                            char* hint,
                                            size_t hint_size)
{
    struct in_addr target_addr;
    struct ifaddrs* ifaddr = NULL;
    struct ifaddrs* item;
    char target_prefix[32];
    char local_ipv4[160] = "";
    bool saw_ipv4 = false;
    bool saw_target_subnet = false;
    const unsigned char* target_bytes;
    uint32_t target_host_order;

    if (!hint || hint_size == 0)
        return;
    hint[0] = '\0';

    if (!host || inet_pton(AF_INET, host, &target_addr) != 1)
        return;

    target_bytes = (const unsigned char*)&target_addr.s_addr;
    snprintf(target_prefix, sizeof(target_prefix), "%u.%u.%u.x",
             (unsigned int)target_bytes[0],
             (unsigned int)target_bytes[1],
             (unsigned int)target_bytes[2]);
    target_host_order = ntohl(target_addr.s_addr);

    errno = 0;
    if (getifaddrs(&ifaddr) != 0)
    {
        char error_buffer[128];
        const char* error_text =
            tcp_diag_error_text(errno, error_buffer, sizeof(error_buffer));
        debug_log_printf("tcp_diag_ipv4_hint_interfaces_failed errno=%d text=\"%s\"",
                         errno, error_text);
        (void)error_text;
        return;
    }

    for (item = ifaddr; item; item = item->ifa_next)
    {
        const struct sockaddr_in* local_addr;
        uint32_t local_host_order;
        uint32_t mask_host_order = 0xffffff00u;
        char address_text[INET_ADDRSTRLEN] = "";

        if (!item->ifa_addr || item->ifa_addr->sa_family != AF_INET)
            continue;
        if (item->ifa_flags & IFF_LOOPBACK)
            continue;
        if (!(item->ifa_flags & IFF_UP))
            continue;

        local_addr = (const struct sockaddr_in*)item->ifa_addr;
        if (!inet_ntop(AF_INET, &local_addr->sin_addr,
                       address_text, sizeof(address_text)))
            snprintf(address_text, sizeof(address_text), "unprintable");

        saw_ipv4 = true;
        tcp_diag_append_local_ipv4(local_ipv4, sizeof(local_ipv4),
                                   item->ifa_name, address_text);

        local_host_order = ntohl(local_addr->sin_addr.s_addr);
        if (item->ifa_netmask &&
            item->ifa_netmask->sa_family == AF_INET)
        {
            const struct sockaddr_in* netmask =
                (const struct sockaddr_in*)item->ifa_netmask;
            const uint32_t configured_mask = ntohl(netmask->sin_addr.s_addr);
            if (configured_mask != 0)
                mask_host_order = configured_mask;
        }

        if (((local_host_order & mask_host_order) ==
             (target_host_order & mask_host_order)) ||
            ((local_host_order & 0xffffff00u) ==
             (target_host_order & 0xffffff00u)))
        {
            saw_target_subnet = true;
        }
    }

    freeifaddrs(ifaddr);

    if (!saw_ipv4)
    {
        snprintf(hint, hint_size, "no device IPv4 address");
        debug_log_printf("tcp_diag_ipv4_hint target=\"%s\" result=\"%s\"",
                         host, hint);
        return;
    }

    if (!saw_target_subnet)
    {
        snprintf(hint, hint_size, "device IPv4 not on %s (local: %s)",
                 target_prefix, local_ipv4[0] ? local_ipv4 : "none");
        debug_log_printf("tcp_diag_ipv4_hint target=\"%s\" result=\"%s\"",
                         host, hint);
        return;
    }

    debug_log_printf("tcp_diag_ipv4_hint target=\"%s\" result=\"target_subnet_present\" local=\"%s\"",
                     host, local_ipv4);
}

static bool tcp_diag_wait_connected(int sockfd, unsigned int timeout_ms,
                                    int* error_out, bool* timed_out)
{
    fd_set write_fds;
    fd_set error_fds;
    struct timeval timeout;
    int rc;
    int socket_error = 0;
    socklen_t socket_error_size = sizeof(socket_error);

    if (error_out)
        *error_out = 0;
    if (timed_out)
        *timed_out = false;

    FD_ZERO(&write_fds);
    FD_ZERO(&error_fds);
    FD_SET(sockfd, &write_fds);
    FD_SET(sockfd, &error_fds);

    timeout.tv_sec = (long)(timeout_ms / 1000u);
    timeout.tv_usec = (long)((timeout_ms % 1000u) * 1000u);

    do
    {
        errno = 0;
        rc = select(sockfd + 1, NULL, &write_fds, &error_fds, &timeout);
    } while (rc < 0 && errno == EINTR);

    if (rc == 0)
    {
        if (timed_out)
            *timed_out = true;
        if (error_out)
            *error_out = ETIMEDOUT;
        return false;
    }

    if (rc < 0)
    {
        if (error_out)
            *error_out = errno;
        return false;
    }

    errno = 0;
    if (getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &socket_error,
                   &socket_error_size) < 0)
    {
        if (error_out)
            *error_out = errno;
        return false;
    }

    if (error_out)
        *error_out = socket_error;
    return socket_error == 0;
}

typedef struct TcpConnectDiag
{
    bool resolve_failed;
    bool saw_address;
    bool last_timeout;
    int last_error;
    char last_error_text[128];
    char endpoint[NI_MAXHOST + NI_MAXSERV + 2];
} TcpConnectDiag;

/*
 * Resolves host:port and attempts a non-blocking connect with a timeout on
 * each address. On success returns true; when keep_socket is set, *fd_out
 * receives a blocking socket with TCP_NODELAY/SO_KEEPALIVE applied, otherwise
 * the probe socket is closed again. log_tag prefixes the debug log lines.
 */
static bool tcp_connect_any(const char* host, int port, unsigned int timeout_ms,
                            bool keep_socket, const char* log_tag,
                            int* fd_out, TcpConnectDiag* diag)
{
    struct addrinfo hints;
    struct addrinfo* result = NULL;
    struct addrinfo* addr;
    char port_text[16];
    int gai_rc;

    memset(diag, 0, sizeof(*diag));
    if (fd_out)
        *fd_out = -1;

    snprintf(port_text, sizeof(port_text), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    gai_rc = getaddrinfo(host, port_text, &hints, &result);
    if (gai_rc != 0)
    {
        const char* gai_text = gai_strerror(gai_rc);
        (void)gai_text;
        debug_log_printf("%s_resolve_failed rc=%d text=\"%s\"",
                         log_tag, gai_rc, gai_text ? gai_text : "");
        diag->resolve_failed = true;
        return false;
    }

    for (addr = result; addr; addr = addr->ai_next)
    {
        int sockfd;
        int old_flags;
        int connect_rc;
        int connect_error = 0;
        bool timed_out = false;
        char numeric_host[NI_MAXHOST];
        char numeric_service[NI_MAXSERV];
        char error_buffer[128];

        diag->saw_address = true;
        tcp_diag_endpoint_text(addr, numeric_host, sizeof(numeric_host),
                               numeric_service, sizeof(numeric_service));
        debug_log_printf("%s_addrinfo endpoint=%s:%s family=%d socktype=%d protocol=%d",
                         log_tag, numeric_host, numeric_service, addr->ai_family,
                         addr->ai_socktype, addr->ai_protocol);

        errno = 0;
        sockfd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
        if (sockfd < 0)
        {
            diag->last_error = errno;
            snprintf(diag->last_error_text, sizeof(diag->last_error_text), "%s",
                     tcp_diag_error_text(diag->last_error, error_buffer,
                                         sizeof(error_buffer)));
            debug_log_printf("%s_socket_failed endpoint=%s:%s family=%d errno=%d text=\"%s\"",
                             log_tag, numeric_host, numeric_service, addr->ai_family,
                             diag->last_error, diag->last_error_text);
            continue;
        }

        errno = 0;
        old_flags = fcntl(sockfd, F_GETFL, 0);
        if (old_flags < 0 || fcntl(sockfd, F_SETFL, old_flags | O_NONBLOCK) < 0)
        {
            diag->last_error = errno;
            snprintf(diag->last_error_text, sizeof(diag->last_error_text), "%s",
                     tcp_diag_error_text(diag->last_error, error_buffer,
                                         sizeof(error_buffer)));
            debug_log_printf("%s_nonblock_failed endpoint=%s:%s errno=%d text=\"%s\"",
                             log_tag, numeric_host, numeric_service,
                             diag->last_error, diag->last_error_text);
            close(sockfd);
            continue;
        }

        errno = 0;
        debug_log_printf("%s_connect_attempt endpoint=%s:%s timeout_ms=%u",
                         log_tag, numeric_host, numeric_service, timeout_ms);
        connect_rc = connect(sockfd, addr->ai_addr, (socklen_t)addr->ai_addrlen);
        if (connect_rc == 0)
        {
            connect_error = 0;
            debug_log_printf("%s_connected endpoint=%s:%s immediate=true fd=%d",
                             log_tag, numeric_host, numeric_service, sockfd);
        }
        else
        {
            connect_error = errno;
            debug_log_printf("%s_connect_pending endpoint=%s:%s errno=%d text=\"%s\"",
                             log_tag, numeric_host, numeric_service, connect_error,
                             tcp_diag_error_text(connect_error, error_buffer,
                                                 sizeof(error_buffer)));
            if (connect_error == EINPROGRESS || connect_error == EWOULDBLOCK)
            {
                if (tcp_diag_wait_connected(sockfd, timeout_ms, &connect_error,
                                            &timed_out))
                {
                    debug_log_printf("%s_connected endpoint=%s:%s immediate=false fd=%d",
                                     log_tag, numeric_host, numeric_service, sockfd);
                    connect_error = 0;
                }
            }
        }

        if (connect_error == 0)
        {
            snprintf(diag->endpoint, sizeof(diag->endpoint), "%s:%s",
                     numeric_host, numeric_service);

            if (!keep_socket)
            {
                close(sockfd);
                freeaddrinfo(result);
                return true;
            }

            {
                int flag = 1;

                if (fcntl(sockfd, F_SETFL, old_flags) < 0)
                {
                    diag->last_error = errno;
                    snprintf(diag->last_error_text, sizeof(diag->last_error_text), "%s",
                             tcp_diag_error_text(diag->last_error, error_buffer,
                                                 sizeof(error_buffer)));
                    debug_log_printf("%s_blocking_restore_failed endpoint=%s:%s errno=%d text=\"%s\"",
                                     log_tag, numeric_host, numeric_service,
                                     diag->last_error, diag->last_error_text);
                    close(sockfd);
                    continue;
                }

#ifdef TCP_NODELAY
                (void)setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY,
                                 (const char*)&flag, sizeof(flag));
#endif
                (void)setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE,
                                 (const char*)&flag, sizeof(flag));
            }

            if (fd_out)
                *fd_out = sockfd;
            else
                close(sockfd);
            freeaddrinfo(result);
            return true;
        }

        diag->last_error = connect_error;
        diag->last_timeout = timed_out;
        snprintf(diag->last_error_text, sizeof(diag->last_error_text), "%s",
                 tcp_diag_error_text(diag->last_error, error_buffer,
                                     sizeof(error_buffer)));
        debug_log_printf("%s_connect_%s endpoint=%s:%s errno=%d text=\"%s\"",
                         log_tag, timed_out ? "timeout" : "error",
                         numeric_host, numeric_service, diag->last_error,
                         diag->last_error_text);
        close(sockfd);
    }

    freeaddrinfo(result);

    if (!diag->saw_address)
        debug_log_printf("%s_no_addresses", log_tag);

    return false;
}

static void tcp_connect_fill_failure_status(const TcpConnectDiag* diag,
                                            char* status_text,
                                            size_t status_text_size)
{
    if (!status_text || status_text_size == 0)
        return;

    if (diag->resolve_failed)
        snprintf(status_text, status_text_size, "TCP resolve failed");
    else if (!diag->saw_address)
        snprintf(status_text, status_text_size, "TCP resolve returned no addresses");
    else if (diag->last_error_text[0])
        snprintf(status_text, status_text_size, "TCP connect %s: %s",
                 diag->last_timeout ? "timed out" : "failed",
                 diag->last_error_text);
    else
        snprintf(status_text, status_text_size, "TCP connect failed");
}

static bool tcp_diag_probe_after_failure(const char* host, int port,
                                         unsigned int timeout_ms,
                                         char* status_text,
                                         size_t status_text_size)
{
    TcpConnectDiag diag;

    if (status_text && status_text_size > 0)
        status_text[0] = '\0';

    debug_log_printf("tcp_diag_begin host=\"%s\" port=%d timeout_ms=%u",
                     host ? host : "", port, timeout_ms);
    tcp_diag_log_interfaces();

    if (tcp_connect_any(host, port, timeout_ms, false, "tcp_diag", NULL, &diag))
    {
        if (status_text && status_text_size > 0)
            snprintf(status_text, status_text_size,
                     "TCP test succeeded after FreeRDP failure");
        return true;
    }

    if (status_text && status_text_size > 0)
    {
        if (diag.resolve_failed || !diag.saw_address)
        {
            tcp_connect_fill_failure_status(&diag, status_text, status_text_size);
        }
        else
        {
            char base_status[160] = "";
            char subnet_hint[160] = "";

            tcp_connect_fill_failure_status(&diag, base_status, sizeof(base_status));
            if (diag.last_timeout)
                tcp_diag_build_ipv4_subnet_hint(host, subnet_hint,
                                                sizeof(subnet_hint));

            if (subnet_hint[0])
                snprintf(status_text, status_text_size, "%s; %s",
                         base_status, subnet_hint);
            else
                snprintf(status_text, status_text_size, "%s", base_status);
        }
    }

    return false;
}

static int tcp_connect_external_socket(const char* host, int port,
                                       unsigned int timeout_ms,
                                       char* status_text,
                                       size_t status_text_size)
{
    TcpConnectDiag diag;
    int sockfd = -1;

    if (status_text && status_text_size > 0)
        status_text[0] = '\0';

    if (!host || !host[0] || port <= 0)
    {
        debug_log_printf("external_tcp_invalid_endpoint host=\"%s\" port=%d",
                         host ? host : "", port);
        if (status_text && status_text_size > 0)
            snprintf(status_text, status_text_size, "invalid TCP endpoint");
        return -1;
    }

    debug_log_printf("external_tcp_begin host=\"%s\" port=%d timeout_ms=%u",
                     host, port, timeout_ms);

    if (tcp_connect_any(host, port, timeout_ms, true, "external_tcp", &sockfd, &diag))
    {
        if (status_text && status_text_size > 0)
            snprintf(status_text, status_text_size,
                     "external TCP socket connected to %s", diag.endpoint);
        return sockfd;
    }

    tcp_connect_fill_failure_status(&diag, status_text, status_text_size);
    return -1;
}

static bool checked_frame_geometry(int width, int height, UINT32 stride,
                                   size_t* row_bytes, size_t* total_bytes)
{
    size_t checked_row_bytes;
    size_t pixels;

    if (width <= 0 || height <= 0)
        return false;
    if ((UINT32)width > RDP_FRAME_MAX_DIMENSION ||
        (UINT32)height > RDP_FRAME_MAX_DIMENSION)
        return false;
    if ((size_t)width > SIZE_MAX / 4u)
        return false;

    checked_row_bytes = (size_t)width * 4u;
    if ((size_t)height > SIZE_MAX / checked_row_bytes)
        return false;

    pixels = (size_t)width * (size_t)height;
    if (pixels > RDP_FRAME_MAX_PIXELS)
        return false;
    if (stride != 0 && (size_t)stride < checked_row_bytes)
        return false;

    if (row_bytes)
        *row_bytes = checked_row_bytes;
    if (total_bytes)
        *total_bytes = checked_row_bytes * (size_t)height;
    return true;
}
#endif

static void mark_thread_exited(RdpClient* client)
{
    if (!client)
        return;

    pthread_mutex_lock(&client->mutex);
    client->thread_exited = true;
    pthread_mutex_unlock(&client->mutex);
}

static void finish_thread(RdpClient* client)
{
    clear_client_config(client);
    mark_thread_exited(client);
}

RdpClient* rdp_client_create(void)
{
    RdpClient* client = (RdpClient*)calloc(1, sizeof(RdpClient));

    if (!client)
        return NULL;

    pthread_mutex_init(&client->mutex, NULL);
#ifdef WITH_FREERDP
    pthread_mutex_init(&client->instance_mutex, NULL);
#endif
    client->state = RDP_CLIENT_STATE_IDLE;
    snprintf(client->status, sizeof(client->status), "Idle");
#ifdef WITH_FREERDP
    client->input_event = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!client->input_event)
    {
        pthread_mutex_destroy(&client->instance_mutex);
        pthread_mutex_destroy(&client->mutex);
        free(client);
        return NULL;
    }
#endif
    return client;
}

void rdp_client_destroy(RdpClient* client)
{
    if (!client)
        return;

    rdp_client_stop(client);
    clear_client_config(client);
    pthread_mutex_lock(&client->mutex);
    clear_frame_locked(client);
    pthread_mutex_unlock(&client->mutex);
#ifdef WITH_FREERDP
    if (client->input_event)
        CloseHandle(client->input_event);
    pthread_mutex_destroy(&client->instance_mutex);
#endif
    pthread_mutex_destroy(&client->mutex);
    free(client);
}

RdpClientState rdp_client_get_state(RdpClient* client, char* status, size_t status_size)
{
    RdpClientState state;

    if (!client)
    {
        if (status && status_size)
            snprintf(status, status_size, "No RDP client");
        return RDP_CLIENT_STATE_FAILED;
    }

    pthread_mutex_lock(&client->mutex);
    state = client->state;
    if (status && status_size)
        snprintf(status, status_size, "%s", client->status);
    pthread_mutex_unlock(&client->mutex);
    return state;
}

bool rdp_client_lock_frame(RdpClient* client, const unsigned char** pixels, int* width,
                           int* height, int* stride, unsigned int* generation)
{
    if (!client || !pixels || !width || !height || !stride || !generation)
        return false;

    pthread_mutex_lock(&client->mutex);

    if (!client->frame || client->frame_width <= 0 || client->frame_height <= 0)
    {
        pthread_mutex_unlock(&client->mutex);
        return false;
    }

    *pixels = client->frame;
    *width = client->frame_width;
    *height = client->frame_height;
    *stride = client->frame_stride;
    *generation = client->frame_generation;
    return true;
}

void rdp_client_unlock_frame(RdpClient* client)
{
    if (client)
        pthread_mutex_unlock(&client->mutex);
}

#ifdef WITH_FREERDP
static char* duplicate_string(const char* src)
{
    size_t len;
    char* dst;

    if (!src)
        src = "";

    len = strlen(src);
    dst = (char*)malloc(len + 1);
    if (!dst)
        return NULL;

    memcpy(dst, src, len + 1);
    return dst;
}

static BbRdpContext* bb_context(freerdp* instance)
{
    if (!instance || !instance->context)
        return NULL;

    return (BbRdpContext*)instance->context;
}

static uint64_t rdp_monotonic_milliseconds(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return ((uint64_t)ts.tv_sec * 1000u) + ((uint64_t)ts.tv_nsec / 1000000u);

    return (uint64_t)time(NULL) * 1000u;
}

static void clear_input_queue_locked(RdpClient* client)
{
    client->input_head = 0;
    client->input_tail = 0;
    client->input_count = 0;
    if (client->input_event)
        ResetEvent(client->input_event);
}

static size_t input_queue_index(const RdpClient* client, size_t offset)
{
    return (client->input_head + offset) % RDP_INPUT_QUEUE_CAPACITY;
}

static bool input_event_is_move_only(const RdpInputEvent* event)
{
    return event && event->type == RDP_INPUT_MOUSE && event->flags == PTR_FLAGS_MOVE;
}

static bool input_event_is_button_release(const RdpInputEvent* event)
{
    const UINT16 button_flags = PTR_FLAGS_BUTTON1 | PTR_FLAGS_BUTTON2 | PTR_FLAGS_BUTTON3;

    return event && event->type == RDP_INPUT_MOUSE &&
           (event->flags & button_flags) != 0 && (event->flags & PTR_FLAGS_DOWN) == 0;
}

static bool input_event_is_critical_release(const RdpInputEvent* event)
{
    if (!event)
        return false;
    if (input_event_is_button_release(event))
        return true;
    return event->type == RDP_INPUT_SCANCODE && !event->pressed;
}

static bool coalesce_last_mouse_move_locked(RdpClient* client, const RdpInputEvent* event)
{
    size_t last;

    if (!input_event_is_move_only(event) || client->input_count == 0)
        return false;

    last = (client->input_tail + RDP_INPUT_QUEUE_CAPACITY - 1u) %
           RDP_INPUT_QUEUE_CAPACITY;
    if (!input_event_is_move_only(&client->input_queue[last]))
        return false;

    client->input_queue[last] = *event;
    return true;
}

static void remove_input_event_locked(RdpClient* client, size_t offset)
{
    size_t i;

    if (offset >= client->input_count)
        return;

    for (i = offset; i + 1u < client->input_count; i++)
    {
        client->input_queue[input_queue_index(client, i)] =
            client->input_queue[input_queue_index(client, i + 1u)];
    }

    client->input_tail = (client->input_tail + RDP_INPUT_QUEUE_CAPACITY - 1u) %
                         RDP_INPUT_QUEUE_CAPACITY;
    client->input_count--;
    if (client->input_count == 0 && client->input_event)
        ResetEvent(client->input_event);
}

static bool drop_oldest_mouse_move_locked(RdpClient* client)
{
    size_t i;

    for (i = 0; i < client->input_count; i++)
    {
        if (input_event_is_move_only(&client->input_queue[input_queue_index(client, i)]))
        {
            remove_input_event_locked(client, i);
            return true;
        }
    }

    return false;
}

static bool queue_input_event(RdpClient* client, const RdpInputEvent* event)
{
    bool queued = false;

    if (!client || !event)
        return false;

    pthread_mutex_lock(&client->mutex);
    if (client->state == RDP_CLIENT_STATE_CONNECTED && client->input_event)
    {
        if (coalesce_last_mouse_move_locked(client, event))
        {
            SetEvent(client->input_event);
            queued = true;
        }
        else
        {
            if (client->input_count >= RDP_INPUT_QUEUE_CAPACITY)
                drop_oldest_mouse_move_locked(client);
            if (client->input_count >= RDP_INPUT_QUEUE_CAPACITY &&
                input_event_is_critical_release(event))
                remove_input_event_locked(client, 0);

            if (client->input_count < RDP_INPUT_QUEUE_CAPACITY)
            {
                client->input_queue[client->input_tail] = *event;
                client->input_tail = (client->input_tail + 1u) % RDP_INPUT_QUEUE_CAPACITY;
                client->input_count++;
                SetEvent(client->input_event);
                queued = true;
            }
        }
    }
    pthread_mutex_unlock(&client->mutex);

    return queued;
}

static bool pop_input_event(RdpClient* client, RdpInputEvent* event)
{
    bool popped = false;

    if (!client || !event)
        return false;

    pthread_mutex_lock(&client->mutex);
    if (client->input_count > 0)
    {
        *event = client->input_queue[client->input_head];
        client->input_head = (client->input_head + 1u) % RDP_INPUT_QUEUE_CAPACITY;
        client->input_count--;
        if (client->input_count == 0 && client->input_event)
            ResetEvent(client->input_event);
        popped = true;
    }
    else if (client->input_event)
    {
        ResetEvent(client->input_event);
    }
    pthread_mutex_unlock(&client->mutex);

    return popped;
}

static void drain_input_queue(RdpClient* client, freerdp* instance)
{
    RdpInputEvent event;

    if (!client || !instance || !instance->context || !instance->context->input)
        return;

    while (pop_input_event(client, &event))
    {
        switch (event.type)
        {
            case RDP_INPUT_MOUSE:
                freerdp_input_send_mouse_event(instance->context->input, event.flags,
                                               event.x, event.y);
                break;

            case RDP_INPUT_UNICODE:
                freerdp_input_send_unicode_keyboard_event(instance->context->input, 0,
                                                          event.code);
                freerdp_input_send_unicode_keyboard_event(instance->context->input,
                                                          KBD_FLAGS_RELEASE, event.code);
                break;

            case RDP_INPUT_SCANCODE:
            {
                UINT16 flags = event.extended ? KBD_FLAGS_EXTENDED : 0;
                if (!event.pressed)
                    flags |= KBD_FLAGS_RELEASE;
                freerdp_input_send_keyboard_event(instance->context->input, flags,
                                                  (UINT8)event.code);
                break;
            }
        }
    }
}

static bool ensure_frame_buffer(RdpClient* client, int width, int height)
{
    size_t needed;
    size_t row_bytes;

    if (!checked_frame_geometry(width, height, 0, &row_bytes, &needed))
        return false;

    if (client->frame_size == needed && client->frame &&
        client->frame_width == width && client->frame_height == height &&
        client->frame_stride == (int)row_bytes)
    {
        return true;
    }

    free(client->frame);
    client->frame = (unsigned char*)malloc(needed);
    if (!client->frame)
    {
        client->frame_size = 0;
        client->frame_width = 0;
        client->frame_height = 0;
        client->frame_stride = 0;
        return false;
    }

    client->frame_size = needed;
    client->frame_width = width;
    client->frame_height = height;
    client->frame_stride = (int)row_bytes;
    memset(client->frame, 0, needed);
    return true;
}

static BOOL bb_begin_paint(rdpContext* context)
{
    rdpGdi* gdi;

    if (!context || !context->gdi)
        return FALSE;

    gdi = context->gdi;
    if (gdi->primary && gdi->primary->hdc && gdi->primary->hdc->hwnd &&
        gdi->primary->hdc->hwnd->invalid)
        gdi->primary->hdc->hwnd->invalid->null = TRUE;

    return TRUE;
}

static BOOL bb_end_paint(rdpContext* context)
{
    BbRdpContext* bb;
    RdpClient* client;
    rdpGdi* gdi;
    int width;
    int height;
    UINT32 src_stride;
    size_t row_bytes;
    int row;

    if (!context || !context->gdi)
        return FALSE;

    bb = (BbRdpContext*)context;
    client = bb->client;
    gdi = context->gdi;

    if (!client || !gdi->primary_buffer)
        return TRUE;

    if (gdi->primary && gdi->primary->hdc && gdi->primary->hdc->hwnd &&
        gdi->primary->hdc->hwnd->invalid && gdi->primary->hdc->hwnd->invalid->null)
        return TRUE;

    width = (int)gdi->width;
    height = (int)gdi->height;
    src_stride = gdi->stride;
    if (!checked_frame_geometry(width, height, src_stride, &row_bytes, NULL))
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "Unsupported RDP frame size or stride");
        return FALSE;
    }

    pthread_mutex_lock(&client->mutex);
    if (!ensure_frame_buffer(client, width, height))
    {
        pthread_mutex_unlock(&client->mutex);
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "Out of memory for RDP frame");
        return FALSE;
    }

    for (row = 0; row < height; row++)
    {
        memcpy(client->frame + ((size_t)row * (size_t)client->frame_stride),
               gdi->primary_buffer + ((size_t)row * (size_t)src_stride),
               row_bytes);
    }

    client->frame_generation++;
    pthread_mutex_unlock(&client->mutex);
    return TRUE;
}

#if BB_HAS_RDPGFX_CLIENT
static BOOL bb_remoteapp_surface_is_auxiliary(const RdpClient* client,
                                              const gdiGfxSurface* surface);
#if BB_HAS_RAIL_CLIENT
static BOOL bb_remoteapp_surface_should_copy(BbRdpContext* bb,
                                             const gdiGfxSurface* surface,
                                             UINT32* visible_width,
                                             UINT32* visible_height);
static void bb_remoteapp_primary_surface_reset(BbRdpContext* bb, const char* reason);
static void bb_remoteapp_preferred_window_reset(BbRdpContext* bb, const char* reason);
#endif
#if BB_HAS_RAIL_CLIENT
static UINT bb_rail_start_cmd_once(RailClientContext* rail, const char* reason);
#endif

static UINT bb_rdpgfx_update_window_from_surface(RdpgfxClientContext* gfx,
                                                 gdiGfxSurface* surface)
{
    rdpGdi* gdi;
    BbRdpContext* bb;
    RdpClient* client;
    UINT32 width;
    UINT32 height;
    size_t total;
    size_t index;
    static unsigned int update_count = 0;
    static unsigned int filtered_count = 0;

    if (!gfx || !surface)
        return CHANNEL_RC_OK;

    gdi = (rdpGdi*)gfx->custom;
    if (!gdi || !gdi->context)
        return CHANNEL_RC_OK;

    bb = (BbRdpContext*)gdi->context;
    client = bb ? bb->client : NULL;
    if (!client || !surface->data || surface->width == 0 || surface->height == 0)
    {
        debug_log_printf("rdpgfx_window_surface skipped client=%p data=%p size=%ux%u",
                         (void*)client, surface ? (void*)surface->data : NULL,
                         surface ? (unsigned int)surface->width : 0u,
                         surface ? (unsigned int)surface->height : 0u);
        return CHANNEL_RC_OK;
    }

    width = surface->width;
    height = surface->height;
    if (width > RDP_FRAME_MAX_DIMENSION || height > RDP_FRAME_MAX_DIMENSION ||
        ((size_t)width * (size_t)height) > RDP_FRAME_MAX_PIXELS)
    {
        debug_log_printf("rdpgfx_window_surface too_large surface=%u size=%ux%u mapped=%ux%u "
                         "target=%ux%u",
                         (unsigned int)surface->surfaceId, (unsigned int)width,
                         (unsigned int)height, (unsigned int)surface->mappedWidth,
                         (unsigned int)surface->mappedHeight,
                         (unsigned int)surface->outputTargetWidth,
                         (unsigned int)surface->outputTargetHeight);
        return CHANNEL_RC_OK;
    }

    if (bb_remoteapp_surface_is_auxiliary(client, surface))
    {
        filtered_count++;
        if (filtered_count <= 16u || (filtered_count % 120u) == 0u)
        {
            debug_log_printf("rdpgfx_window_surface filtered_aux count=%u surface=%u "
                             "window=%llu size=%ux%u mapped=%ux%u target=%ux%u",
                             filtered_count, (unsigned int)surface->surfaceId,
                             (unsigned long long)surface->windowId, (unsigned int)width,
                             (unsigned int)height, (unsigned int)surface->mappedWidth,
                             (unsigned int)surface->mappedHeight,
                             (unsigned int)surface->outputTargetWidth,
                             (unsigned int)surface->outputTargetHeight);
        }
        return CHANNEL_RC_OK;
    }

#if BB_HAS_RAIL_CLIENT
    if (!bb_remoteapp_surface_should_copy(bb, surface, NULL, NULL))
        return CHANNEL_RC_OK;
#endif

    pthread_mutex_lock(&client->mutex);
    if (!ensure_frame_buffer(client, (int)width, (int)height))
    {
        pthread_mutex_unlock(&client->mutex);
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "Out of memory for RemoteApp frame");
        return ERROR_INTERNAL_ERROR;
    }

    if (!freerdp_image_copy(client->frame, PIXEL_FORMAT_RGBA32,
                            (UINT32)client->frame_stride, 0, 0, width, height,
                            surface->data, surface->format, surface->scanline, 0, 0,
                            NULL, FREERDP_FLIP_NONE))
    {
        pthread_mutex_unlock(&client->mutex);
        debug_log_printf("rdpgfx_window_surface copy_failed surface=%u size=%ux%u format=0x%08x "
                         "scanline=%u",
                         (unsigned int)surface->surfaceId, (unsigned int)width,
                         (unsigned int)height, (unsigned int)surface->format,
                         (unsigned int)surface->scanline);
        return ERROR_INTERNAL_ERROR;
    }

    total = (size_t)width * (size_t)height;
    for (index = 0; index < total; index++)
    {
        UINT32* pixels = (UINT32*)client->frame;
        if ((pixels[index] & 0x00FFFFFFu) != 0)
            pixels[index] |= 0xFF000000u;
    }

    client->frame_generation++;
    pthread_mutex_unlock(&client->mutex);

    update_count++;
    if (update_count <= 8u || (update_count % 120u) == 0u)
    {
        debug_log_printf("rdpgfx_window_surface copied count=%u surface=%u window=%llu "
                         "size=%ux%u mapped=%ux%u target=%ux%u format=0x%08x scanline=%u",
                         update_count, (unsigned int)surface->surfaceId,
                         (unsigned long long)surface->windowId, (unsigned int)width,
                         (unsigned int)height, (unsigned int)surface->mappedWidth,
                         (unsigned int)surface->mappedHeight,
                         (unsigned int)surface->outputTargetWidth,
                         (unsigned int)surface->outputTargetHeight,
                         (unsigned int)surface->format, (unsigned int)surface->scanline);
    }

#if BB_HAS_RAIL_CLIENT
    if (client->config.remote_app && bb && bb->rail && !bb->rail_exec_sent &&
        !bb->rail_arc_completed)
    {
        if (!bb->rail_surface_fallback_ready)
        {
            bb->rail_surface_fallback_ready = TRUE;
            debug_log_printf("rail_surface_fallback_ready surface=%u window=%llu "
                             "size=%ux%u mapped=%ux%u target=%ux%u",
                             (unsigned int)surface->surfaceId,
                             (unsigned long long)surface->windowId,
                             (unsigned int)width, (unsigned int)height,
                             (unsigned int)surface->mappedWidth,
                             (unsigned int)surface->mappedHeight,
                             (unsigned int)surface->outputTargetWidth,
                             (unsigned int)surface->outputTargetHeight);
        }
        (void)bb_rail_start_cmd_once(bb->rail, "rdpgfx_surface_fallback");
    }
#endif

    return CHANNEL_RC_OK;
}
#endif

static BOOL bb_desktop_resize(rdpContext* context)
{
    rdpSettings* settings;
    UINT32 width;
    UINT32 height;
    BbRdpContext* bb;

    if (!context || !context->gdi)
        return FALSE;

    settings = context->settings;
    width = freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth);
    height = freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight);
    if (width == 0 || height == 0 || width > RDP_FRAME_MAX_DIMENSION ||
        height > RDP_FRAME_MAX_DIMENSION ||
        ((size_t)width * (size_t)height) > RDP_FRAME_MAX_PIXELS)
    {
        bb = (BbRdpContext*)context;
        if (bb->client)
            set_client_status(bb->client, RDP_CLIENT_STATE_FAILED,
                              "Unsupported server desktop resize");
        return FALSE;
    }

    return gdi_resize(context->gdi, width, height);
}

static BOOL bb_play_sound(rdpContext* context, const PLAY_SOUND_UPDATE* play_sound)
{
    (void)context;
    (void)play_sound;
    return TRUE;
}

static BOOL bb_keyboard_indicators(rdpContext* context, UINT16 led_flags)
{
    (void)context;
    (void)led_flags;
    return TRUE;
}

static BOOL bb_keyboard_ime(rdpContext* context, UINT16 ime_id, UINT32 ime_state,
                            UINT32 ime_conv_mode)
{
    (void)context;
    (void)ime_id;
    (void)ime_state;
    (void)ime_conv_mode;
    return TRUE;
}

#if BB_HAS_RDPGFX_CLIENT
static void bb_remoteapp_surface_visible_size(const gdiGfxSurface* surface,
                                              UINT32* visible_width,
                                              UINT32* visible_height)
{
    UINT32 width = 0;
    UINT32 height = 0;

    if (surface)
    {
        width = surface->mappedWidth ? surface->mappedWidth :
                (surface->outputTargetWidth ? surface->outputTargetWidth :
                 surface->width);
        height = surface->mappedHeight ? surface->mappedHeight :
                 (surface->outputTargetHeight ? surface->outputTargetHeight :
                  surface->height);
    }

    if (visible_width)
        *visible_width = width;
    if (visible_height)
        *visible_height = height;
}

#if BB_HAS_RAIL_CLIENT
static uint64_t bb_remoteapp_surface_score(const RdpClient* client,
                                           const gdiGfxSurface* surface,
                                           UINT32 visible_width,
                                           UINT32 visible_height)
{
    UINT32 score_width;
    UINT32 score_height;

    if (!client || !surface || visible_width == 0 || visible_height == 0)
        return 0;

    score_width = visible_width;
    score_height = visible_height;

    if (client->config.width > 0 && score_width > (UINT32)client->config.width)
        score_width = (UINT32)client->config.width;
    if (client->config.height > 0 && score_height > (UINT32)client->config.height)
        score_height = (UINT32)client->config.height;

    return (uint64_t)score_width * (uint64_t)score_height;
}

static BOOL bb_remoteapp_window_is_banner_like(const RdpClient* client,
                                               UINT32 visible_width,
                                               UINT32 visible_height)
{
    UINT32 wide_threshold;
    UINT32 short_threshold;

    if (!client || client->config.width <= 0 || client->config.height <= 0)
        return FALSE;

    wide_threshold = ((UINT32)client->config.width * 2u) / 3u;
    short_threshold = ((UINT32)client->config.height * 2u) / 3u;

    return (visible_width >= wide_threshold && visible_height < short_threshold) ?
               TRUE :
               FALSE;
}

static BOOL bb_remoteapp_surface_is_promotable(const RdpClient* client,
                                               UINT32 visible_width,
                                               UINT32 visible_height)
{
    UINT32 min_width;
    UINT32 min_height;

    if (!client || !client->config.remote_app)
        return TRUE;
    if (client->config.width <= 0 || client->config.height <= 0)
        return TRUE;

    min_width = (UINT32)client->config.width / 3u;
    min_height = (UINT32)client->config.height / 3u;

    if (min_width < RDP_REMOTEAPP_SURFACE_MIN_WIDTH)
        min_width = RDP_REMOTEAPP_SURFACE_MIN_WIDTH;
    if (min_height < RDP_REMOTEAPP_SURFACE_MIN_HEIGHT)
        min_height = RDP_REMOTEAPP_SURFACE_MIN_HEIGHT;

    if (bb_remoteapp_window_is_banner_like(client, visible_width, visible_height))
        return FALSE;

    return (visible_width >= min_width && visible_height >= min_height) ? TRUE : FALSE;
}

static void bb_remoteapp_primary_surface_set(BbRdpContext* bb,
                                             const gdiGfxSurface* surface,
                                             UINT32 visible_width,
                                             UINT32 visible_height,
                                             uint64_t score,
                                             const char* reason)
{
    (void)reason;

    if (!bb || !surface)
        return;

    bb->rail_primary_surface_selected = TRUE;
    bb->rail_primary_surface_id = surface->surfaceId;
    bb->rail_primary_window_id = (uint64_t)surface->windowId;
    bb->rail_primary_surface_score = score;
    bb->rail_primary_visible_width = visible_width;
    bb->rail_primary_visible_height = visible_height;

    debug_log_printf("remoteapp_primary_surface_%s surface=%u window=%llu "
                     "size=%ux%u mapped=%ux%u target=%ux%u visible=%ux%u score=%llu",
                     reason ? reason : "set",
                     (unsigned int)surface->surfaceId,
                     (unsigned long long)surface->windowId,
                     (unsigned int)surface->width,
                     (unsigned int)surface->height,
                     (unsigned int)surface->mappedWidth,
                     (unsigned int)surface->mappedHeight,
                     (unsigned int)surface->outputTargetWidth,
                     (unsigned int)surface->outputTargetHeight,
                     (unsigned int)visible_width,
                     (unsigned int)visible_height,
                     (unsigned long long)score);
}

static void bb_remoteapp_primary_surface_reset(BbRdpContext* bb, const char* reason)
{
    (void)reason;

    if (!bb)
        return;

    if (bb->rail_primary_surface_selected)
    {
        debug_log_printf("remoteapp_primary_surface_reset reason=\"%s\" surface=%u "
                         "window=%llu score=%llu",
                         reason ? reason : "",
                         (unsigned int)bb->rail_primary_surface_id,
                         (unsigned long long)bb->rail_primary_window_id,
                         (unsigned long long)bb->rail_primary_surface_score);
    }

    bb->rail_primary_surface_selected = FALSE;
    bb->rail_primary_surface_id = 0;
    bb->rail_primary_window_id = 0;
    bb->rail_primary_surface_score = 0;
    bb->rail_primary_visible_width = 0;
    bb->rail_primary_visible_height = 0;
    bb->rail_non_primary_filter_count = 0;
}

static void bb_remoteapp_preferred_window_reset(BbRdpContext* bb, const char* reason)
{
    (void)reason;

    if (!bb)
        return;

    if (bb->rail_preferred_window_id)
    {
        debug_log_printf("remoteapp_preferred_window_reset reason=\"%s\" window=%llu",
                         reason ? reason : "",
                         (unsigned long long)bb->rail_preferred_window_id);
    }

    bb->rail_preferred_window_id = 0;
    bb->rail_preferred_window_width = 0;
    bb->rail_preferred_window_height = 0;
}

static BOOL bb_remoteapp_surface_should_copy(BbRdpContext* bb,
                                             const gdiGfxSurface* surface,
                                             UINT32* visible_width_out,
                                             UINT32* visible_height_out)
{
    RdpClient* client;
    UINT32 visible_width;
    UINT32 visible_height;
    uint64_t score;
    BOOL same_surface;
    BOOL same_window;
    BOOL preferred_window;
    uint64_t switch_margin;
    uint64_t viewport_area = 0;

    if (!bb || !surface || !bb->client || !bb->client->config.remote_app)
        return TRUE;

    client = bb->client;
    bb_remoteapp_surface_visible_size(surface, &visible_width, &visible_height);
    if (visible_width_out)
        *visible_width_out = visible_width;
    if (visible_height_out)
        *visible_height_out = visible_height;

    score = bb_remoteapp_surface_score(client, surface, visible_width, visible_height);
    if (!bb_remoteapp_surface_is_promotable(client, visible_width, visible_height))
    {
        bb->rail_non_primary_filter_count++;
        if (bb->rail_non_primary_filter_count <= 16u ||
            (bb->rail_non_primary_filter_count % 120u) == 0u)
        {
            debug_log_printf("rdpgfx_window_surface filtered_remoteapp_small count=%u "
                             "surface=%u window=%llu size=%ux%u mapped=%ux%u "
                             "target=%ux%u visible=%ux%u score=%llu",
                             (unsigned int)bb->rail_non_primary_filter_count,
                             (unsigned int)surface->surfaceId,
                             (unsigned long long)surface->windowId,
                             (unsigned int)surface->width,
                             (unsigned int)surface->height,
                             (unsigned int)surface->mappedWidth,
                             (unsigned int)surface->mappedHeight,
                             (unsigned int)surface->outputTargetWidth,
                             (unsigned int)surface->outputTargetHeight,
                             (unsigned int)visible_width,
                             (unsigned int)visible_height,
                             (unsigned long long)score);
        }
        return FALSE;
    }

    if (!bb->rail_primary_surface_selected)
    {
        bb_remoteapp_primary_surface_set(bb, surface, visible_width, visible_height,
                                         score, "select");
        return TRUE;
    }

    same_window = (surface->windowId != 0 &&
                   (uint64_t)surface->windowId == bb->rail_primary_window_id) ? TRUE : FALSE;
    same_surface = (surface->surfaceId == bb->rail_primary_surface_id &&
                    (bb->rail_primary_window_id == 0 || surface->windowId == 0 ||
                     same_window)) ? TRUE : FALSE;
    preferred_window = (surface->windowId != 0 && bb->rail_preferred_window_id != 0 &&
                        (uint64_t)surface->windowId == bb->rail_preferred_window_id) ?
                           TRUE :
                           FALSE;
    if (same_surface || same_window)
    {
        if (score > bb->rail_primary_surface_score)
        {
            bb->rail_primary_surface_id = surface->surfaceId;
            bb->rail_primary_surface_score = score;
            bb->rail_primary_visible_width = visible_width;
            bb->rail_primary_visible_height = visible_height;
        }
        return TRUE;
    }

    if (preferred_window)
    {
        bb_remoteapp_primary_surface_set(bb, surface, visible_width, visible_height,
                                         score, "focus");
        return TRUE;
    }

    switch_margin = bb->rail_primary_surface_score / 20u;
    if (client->config.width > 0 && client->config.height > 0)
    {
        viewport_area = (uint64_t)client->config.width * (uint64_t)client->config.height;
        if (switch_margin < viewport_area / 50u)
            switch_margin = viewport_area / 50u;
    }

    if (score > bb->rail_primary_surface_score + switch_margin)
    {
        bb_remoteapp_primary_surface_set(bb, surface, visible_width, visible_height,
                                         score, "switch");
        return TRUE;
    }

    bb->rail_non_primary_filter_count++;
    if (bb->rail_non_primary_filter_count <= 16u ||
        (bb->rail_non_primary_filter_count % 120u) == 0u)
    {
        debug_log_printf("rdpgfx_window_surface filtered_non_primary count=%u "
                         "surface=%u window=%llu size=%ux%u mapped=%ux%u target=%ux%u "
                         "visible=%ux%u score=%llu primary_surface=%u "
                         "primary_window=%llu primary_score=%llu",
                         (unsigned int)bb->rail_non_primary_filter_count,
                         (unsigned int)surface->surfaceId,
                         (unsigned long long)surface->windowId,
                         (unsigned int)surface->width,
                         (unsigned int)surface->height,
                         (unsigned int)surface->mappedWidth,
                         (unsigned int)surface->mappedHeight,
                         (unsigned int)surface->outputTargetWidth,
                         (unsigned int)surface->outputTargetHeight,
                         (unsigned int)visible_width,
                         (unsigned int)visible_height,
                         (unsigned long long)score,
                         (unsigned int)bb->rail_primary_surface_id,
                         (unsigned long long)bb->rail_primary_window_id,
                         (unsigned long long)bb->rail_primary_surface_score);
    }

    return FALSE;
}
#endif

static BOOL bb_remoteapp_surface_is_auxiliary(const RdpClient* client,
                                              const gdiGfxSurface* surface)
{
    UINT32 visible_width;
    UINT32 visible_height;
    UINT32 min_width;
    UINT32 min_height;

    if (!client || !surface || !client->config.remote_app)
        return FALSE;

    bb_remoteapp_surface_visible_size(surface, &visible_width, &visible_height);

    min_width = (client->config.width > 0) ?
                    (UINT32)client->config.width / 3u :
                    RDP_REMOTEAPP_SURFACE_MIN_WIDTH;
    min_height = (client->config.height > 0) ?
                     (UINT32)client->config.height / 6u :
                     RDP_REMOTEAPP_SURFACE_MIN_HEIGHT;

    if (min_width < RDP_REMOTEAPP_SURFACE_MIN_WIDTH)
        min_width = RDP_REMOTEAPP_SURFACE_MIN_WIDTH;
    if (min_height < RDP_REMOTEAPP_SURFACE_MIN_HEIGHT)
        min_height = RDP_REMOTEAPP_SURFACE_MIN_HEIGHT;

    return (visible_width < min_width || visible_height < min_height) ? TRUE : FALSE;
}
#endif

#if BB_HAS_RAIL_CLIENT
static UINT bb_rail_start_cmd_once(RailClientContext* rail, const char* reason);

static BOOL bb_remoteapp_logon_type_is_reconnect_selection(UINT32 type)
{
    return (type == LOGON_MSG_RECONNECT_OPTIONS) ? TRUE : FALSE;
}

static BOOL bb_remoteapp_logon_type_is_active_handoff(UINT32 type)
{
    return (type == LOGON_MSG_BUMP_OPTIONS) ? TRUE : FALSE;
}

static void bb_remoteapp_block_session_selection(BbRdpContext* bb, const char* reason,
                                                 UINT32 data, UINT32 type)
{
    const char* message = "RemoteApp blocked: log off old sessions";
    const char* hint = "logoff disconnected sessions";
    (void)reason;
    (void)data;
    (void)type;

    if (!bb || !bb->client || !bb->client->config.remote_app)
        return;

    bb->rail_session_selection_seen = TRUE;
    bb->rail_exec_retry_pending = FALSE;
    bb->rail_exec_sent = FALSE;

    pthread_mutex_lock(&bb->client->mutex);
    bb->client->stop_requested = true;
    pthread_mutex_unlock(&bb->client->mutex);

    if (!bb->rail_session_selection_blocked)
    {
        bb->rail_session_selection_blocked = TRUE;
        set_client_status(bb->client, RDP_CLIENT_STATE_FAILED, "%s", message);
    }

    debug_log_printf("remoteapp_session_selection_blocked reason=\"%s\" "
                     "data=0x%08x type=0x%08x abort=true hint=\"%s\"",
                     reason ? reason : "", (unsigned int)data, (unsigned int)type, hint);
    (void)hint;
    (void)freerdp_abort_connect_context(&bb->context);
}

static UINT bb_rail_server_execute_result(RailClientContext* rail,
                                          const RAIL_EXEC_RESULT_ORDER* exec_result)
{
    BbRdpContext* bb = NULL;

    if (!rail || !exec_result)
        return ERROR_INVALID_PARAMETER;

    bb = (BbRdpContext*)rail->custom;
    debug_log_printf("rail_execute_result exec_result=0x%04x raw_result=0x%08x",
                     (unsigned int)exec_result->execResult,
                     (unsigned int)exec_result->rawResult);

    if (exec_result->execResult == RAIL_EXEC_S_OK)
    {
        if (bb)
        {
            bb->rail_exec_retry_pending = FALSE;
            if (bb->client)
                set_client_status(bb->client, RDP_CLIENT_STATE_CONNECTED, "RemoteApp running");
        }
        return CHANNEL_RC_OK;
    }

    if (bb && bb->client &&
        exec_result->execResult == RAIL_EXEC_E_HOOK_NOT_LOADED)
    {
        UINT32 delay_ms;
        const UINT32 max_retry_count = bb->rail_active_session_handoff_seen ?
                                           RDP_REMOTEAPP_EXEC_ACTIVE_HANDOFF_MAX :
                                           RDP_REMOTEAPP_EXEC_RETRY_MAX;

        if (bb->rail_session_selection_seen || bb->rail_session_selection_blocked)
        {
            bb_remoteapp_block_session_selection(bb, "rail_hook_not_loaded_after_session_selection",
                                                 exec_result->rawResult,
                                                 exec_result->execResult);
            return CHANNEL_RC_OK;
        }

        if (bb->rail_exec_retry_count >= max_retry_count)
        {
            pthread_mutex_lock(&bb->client->mutex);
            bb->client->stop_requested = true;
            pthread_mutex_unlock(&bb->client->mutex);

            bb->rail_exec_retry_pending = FALSE;
            bb->rail_exec_sent = FALSE;
            set_client_status(bb->client, RDP_CLIENT_STATE_FAILED,
                              "RemoteApp launch timed out: 0x%04x raw=0x%08x",
                              (unsigned int)exec_result->execResult,
                              (unsigned int)exec_result->rawResult);
            debug_log_printf("rail_execute_retry_give_up count=%u raw_result=0x%08x "
                              "active_session_handoff_seen=%s max=%u hint=\"%s\"",
                             (unsigned int)bb->rail_exec_retry_count,
                             (unsigned int)exec_result->rawResult,
                             bb->rail_active_session_handoff_seen ? "true" : "false",
                             (unsigned int)max_retry_count,
                              bb->rail_active_session_handoff_seen ?
                                  "RemoteApp hook did not load after active session handoff" :
                                  "RemoteApp hook did not load");
            return CHANNEL_RC_OK;
        }

        delay_ms = (bb->rail_exec_retry_count < RDP_REMOTEAPP_EXEC_RETRY_FAST_MAX) ?
                       RDP_REMOTEAPP_EXEC_RETRY_DELAY_MS :
                       RDP_REMOTEAPP_EXEC_RETRY_SLOW_DELAY_MS;

        bb->rail_exec_retry_count++;
        bb->rail_exec_retry_pending = TRUE;
        bb->rail_exec_retry_after_ms = rdp_monotonic_milliseconds() + delay_ms;
        bb->rail_exec_sent = FALSE;
        set_client_status(bb->client, RDP_CLIENT_STATE_CONNECTED,
                          (delay_ms == RDP_REMOTEAPP_EXEC_RETRY_DELAY_MS) ?
                              "RemoteApp launch retrying" :
                              "RemoteApp launch waiting");
        debug_log_printf("rail_execute_retry_scheduled count=%u delay_ms=%u raw_result=0x%08x "
                         "hook_not_loaded=true active_session_handoff_seen=%s",
                         (unsigned int)bb->rail_exec_retry_count,
                         (unsigned int)delay_ms,
                         (unsigned int)exec_result->rawResult,
                         bb->rail_active_session_handoff_seen ? "true" : "false");
        return CHANNEL_RC_OK;
    }

    if (bb && bb->client)
        set_client_status(bb->client, RDP_CLIENT_STATE_FAILED,
                          "RemoteApp launch failed: 0x%04x raw=0x%08x",
                          (unsigned int)exec_result->execResult,
                          (unsigned int)exec_result->rawResult);

    return CHANNEL_RC_OK;
}

static void bb_rail_process_pending_retry(freerdp* instance)
{
    BbRdpContext* bb = bb_context(instance);

    if (!bb || !bb->rail || !bb->rail_exec_retry_pending)
        return;

    if (rdp_monotonic_milliseconds() < bb->rail_exec_retry_after_ms)
        return;

    bb->rail_exec_retry_pending = FALSE;
    bb->rail_exec_sent = FALSE;
    debug_log_printf("rail_execute_retry_firing count=%u",
                     (unsigned int)bb->rail_exec_retry_count);
    (void)bb_rail_start_cmd_once(bb->rail, "execute_result_retry");
}

static UINT bb_rail_server_system_param(RailClientContext* rail,
                                        const RAIL_SYSPARAM_ORDER* sysparam)
{
    (void)rail;
    (void)sysparam;
    return CHANNEL_RC_OK;
}

static UINT bb_rail_server_local_move_size(RailClientContext* rail,
                                           const RAIL_LOCALMOVESIZE_ORDER* local_move_size)
{
    (void)rail;
    (void)local_move_size;
    return CHANNEL_RC_OK;
}

static UINT bb_rail_server_min_max_info(RailClientContext* rail,
                                        const RAIL_MINMAXINFO_ORDER* min_max_info)
{
    (void)rail;
    (void)min_max_info;
    return CHANNEL_RC_OK;
}

static UINT bb_rail_server_language_bar_info(RailClientContext* rail,
                                             const RAIL_LANGBAR_INFO_ORDER* lang_bar_info)
{
    (void)rail;
    (void)lang_bar_info;
    return CHANNEL_RC_OK;
}

static UINT bb_rail_server_get_appid_response(RailClientContext* rail,
                                              const RAIL_GET_APPID_RESP_ORDER* appid_response)
{
    (void)rail;
    (void)appid_response;
    return CHANNEL_RC_OK;
}

static UINT bb_rail_start_cmd_once(RailClientContext* rail, const char* reason)
{
    BbRdpContext* bb;
    const char* app;
    UINT rc;
    (void)reason;

    if (!rail)
        return ERROR_INVALID_PARAMETER;

    bb = (BbRdpContext*)rail->custom;
    if (!bb)
    {
        debug_log_printf("rail_start_cmd skipped reason=\"%s\" missing_context",
                         reason ? reason : "");
        return ERROR_INVALID_PARAMETER;
    }

    if (bb->rail_exec_sent)
    {
        debug_log_printf("rail_start_cmd skipped reason=\"%s\" already_sent",
                         reason ? reason : "");
        return CHANNEL_RC_OK;
    }

    if (bb->rail_exec_retry_pending)
    {
        debug_log_printf("rail_start_cmd skipped reason=\"%s\" retry_pending count=%u",
                         reason ? reason : "",
                         (unsigned int)bb->rail_exec_retry_count);
        return CHANNEL_RC_OK;
    }

    if (!bb->rail_arc_completed && !bb->rail_surface_fallback_ready)
    {
        debug_log_printf("rail_start_cmd deferred reason=\"%s\" waiting_for_remoteapp_ready=true "
                         "arc_completed=false surface_fallback=false",
                         reason ? reason : "");
        return CHANNEL_RC_OK;
    }

    app = bb->context.settings ?
              freerdp_settings_get_string(bb->context.settings,
                                          FreeRDP_RemoteApplicationProgram) :
              NULL;
    debug_log_printf("rail_start_cmd begin reason=\"%s\" app=\"%s\"",
                     reason ? reason : "", app ? app : "");
    if (!app || !*app)
        return CHANNEL_RC_OK;

    bb->rail_exec_sent = TRUE;
    rc = client_rail_server_start_cmd(rail);
    debug_log_printf("rail_start_cmd end reason=\"%s\" rc=%u",
                     reason ? reason : "", (unsigned int)rc);
    if (rc != CHANNEL_RC_OK)
    {
        bb->rail_exec_sent = FALSE;
        if (bb->client)
            set_client_status(bb->client, RDP_CLIENT_STATE_FAILED,
                              "RemoteApp start command failed: %u",
                              (unsigned int)rc);
    }

    return rc;
}

static UINT bb_rail_server_handshake(RailClientContext* rail,
                                     const RAIL_HANDSHAKE_ORDER* handshake)
{
    BbRdpContext* bb = rail ? (BbRdpContext*)rail->custom : NULL;

    (void)handshake;

    debug_log_printf("rail_server_handshake remoteapp_ready=true");
    if (bb)
        bb->rail_arc_completed = TRUE;
    (void)bb_rail_start_cmd_once(rail, "rail_handshake");
    return CHANNEL_RC_OK;
}

static UINT bb_rail_server_handshake_ex(RailClientContext* rail,
                                        const RAIL_HANDSHAKE_EX_ORDER* handshake_ex)
{
    BbRdpContext* bb = rail ? (BbRdpContext*)rail->custom : NULL;

    (void)handshake_ex;

    debug_log_printf("rail_server_handshake_ex remoteapp_ready=true");
    if (bb)
        bb->rail_arc_completed = TRUE;
    (void)bb_rail_start_cmd_once(rail, "rail_handshake_ex");
    return CHANNEL_RC_OK;
}

static BOOL bb_rail_monitored_desktop(rdpContext* context,
                                      const WINDOW_ORDER_INFO* order_info,
                                      const MONITORED_DESKTOP_ORDER* monitored_desktop)
{
    BbRdpContext* bb;
    const UINT32 flags = order_info ? order_info->fieldFlags : 0;

    (void)monitored_desktop;

    if (!context || !order_info)
        return FALSE;

    bb = (BbRdpContext*)context;
    if ((flags & WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED) && bb->rail)
    {
        UINT rc;

        debug_log_printf("rail_monitored_desktop arc_completed");
        bb->rail_arc_completed = TRUE;
        bb->rail_surface_fallback_ready = TRUE;
        rc = bb_rail_start_cmd_once(bb->rail, "monitored_desktop");
        if (rc != CHANNEL_RC_OK)
            return FALSE;
    }

    return TRUE;
}

static BOOL bb_rail_non_monitored_desktop(rdpContext* context,
                                          const WINDOW_ORDER_INFO* order_info)
{
    (void)context;
    (void)order_info;
    debug_log_printf("rail_non_monitored_desktop window=0x%08x flags=0x%08x",
                     order_info ? (unsigned int)order_info->windowId : 0u,
                     order_info ? (unsigned int)order_info->fieldFlags : 0u);
    return TRUE;
}

static BOOL bb_rail_window_state(rdpContext* context,
                                 const WINDOW_ORDER_INFO* order_info,
                                 const WINDOW_STATE_ORDER* window_state)
{
    BbRdpContext* bb = (BbRdpContext*)context;

    if (!order_info || !window_state)
        return FALSE;

    debug_log_printf("rail_window_state window=0x%08x flags=0x%08x owner=0x%08x "
                     "show=%u client=%ux%u window=%ux%u offset=%d,%d visible_rects=%u",
                     (unsigned int)order_info->windowId,
                     (unsigned int)order_info->fieldFlags,
                     (unsigned int)window_state->ownerWindowId,
                     (unsigned int)window_state->showState,
                     (unsigned int)window_state->clientAreaWidth,
                     (unsigned int)window_state->clientAreaHeight,
                     (unsigned int)window_state->windowWidth,
                     (unsigned int)window_state->windowHeight,
                     (int)window_state->windowOffsetX,
                     (int)window_state->windowOffsetY,
                     (unsigned int)window_state->numVisibilityRects);
#if BB_HAS_RDPGFX_CLIENT
    if (bb && bb->client && bb->client->config.remote_app)
    {
        UINT32 width = window_state->clientAreaWidth ?
                           window_state->clientAreaWidth :
                           window_state->windowWidth;
        UINT32 height = window_state->clientAreaHeight ?
                            window_state->clientAreaHeight :
                            window_state->windowHeight;

        if (bb_remoteapp_surface_is_promotable(bb->client, width, height))
        {
            bb->rail_preferred_window_id = (uint64_t)order_info->windowId;
            bb->rail_preferred_window_width = width;
            bb->rail_preferred_window_height = height;
            debug_log_printf("remoteapp_preferred_window window=0x%08x "
                             "client=%ux%u window_size=%ux%u show=%u",
                             (unsigned int)order_info->windowId,
                             (unsigned int)window_state->clientAreaWidth,
                             (unsigned int)window_state->clientAreaHeight,
                             (unsigned int)window_state->windowWidth,
                             (unsigned int)window_state->windowHeight,
                             (unsigned int)window_state->showState);
        }
        else
        {
            debug_log_printf("remoteapp_preferred_window_skip window=0x%08x "
                             "client=%ux%u window_size=%ux%u show=%u",
                             (unsigned int)order_info->windowId,
                             (unsigned int)window_state->clientAreaWidth,
                             (unsigned int)window_state->clientAreaHeight,
                             (unsigned int)window_state->windowWidth,
                             (unsigned int)window_state->windowHeight,
                             (unsigned int)window_state->showState);
        }
    }
#endif
    return TRUE;
}

static BOOL bb_rail_window_delete(rdpContext* context,
                                  const WINDOW_ORDER_INFO* order_info)
{
    BbRdpContext* bb = (BbRdpContext*)context;

    debug_log_printf("rail_window_delete window=0x%08x flags=0x%08x",
                     order_info ? (unsigned int)order_info->windowId : 0u,
                     order_info ? (unsigned int)order_info->fieldFlags : 0u);
#if BB_HAS_RDPGFX_CLIENT
    if (bb && order_info && bb->rail_primary_surface_selected &&
        (uint64_t)order_info->windowId == bb->rail_primary_window_id)
    {
        bb_remoteapp_primary_surface_reset(bb, "rail_window_delete");
    }
    if (bb && order_info && bb->rail_preferred_window_id &&
        (uint64_t)order_info->windowId == bb->rail_preferred_window_id)
    {
        bb_remoteapp_preferred_window_reset(bb, "rail_window_delete");
    }
#else
    (void)bb;
#endif
    return TRUE;
}

static void bb_channel_connected(void* context, const ChannelConnectedEventArgs* e)
{
    BbRdpContext* bb = (BbRdpContext*)context;

    if (!bb || !e || !e->name)
        return;

    debug_log_printf("channel_connected name=\"%s\" interface=%p", e->name, e->pInterface);
    if (strcmp(e->name, RAIL_SVC_CHANNEL_NAME) == 0)
    {
#if BB_HAS_RDPGFX_CLIENT
        bb_remoteapp_primary_surface_reset(bb, "rail_channel_connected");
        bb_remoteapp_preferred_window_reset(bb, "rail_channel_connected");
#endif
        bb->rail = (RailClientContext*)e->pInterface;
        bb->rail_exec_sent = FALSE;
        bb->rail_arc_completed = FALSE;
        bb->rail_surface_fallback_ready = FALSE;
        bb->rail_exec_retry_count = 0;
        bb->rail_exec_retry_pending = FALSE;
        bb->rail_exec_retry_after_ms = 0;
        if (bb->rail)
        {
            bb->rail->custom = bb;
            bb->rail->ServerSystemParam = bb_rail_server_system_param;
            bb->rail->ServerExecuteResult = bb_rail_server_execute_result;
            bb->rail->ServerHandshake = bb_rail_server_handshake;
            bb->rail->ServerHandshakeEx = bb_rail_server_handshake_ex;
            bb->rail->ServerLocalMoveSize = bb_rail_server_local_move_size;
            bb->rail->ServerMinMaxInfo = bb_rail_server_min_max_info;
            bb->rail->ServerLanguageBarInfo = bb_rail_server_language_bar_info;
            bb->rail->ServerGetAppIdResponse = bb_rail_server_get_appid_response;
            debug_log_printf("rail_callbacks_installed handshake=true monitored_desktop=true");
        }
    }
#if BB_HAS_RDPGFX_CLIENT
    else if (strcmp(e->name, RDPGFX_DVC_CHANNEL_NAME) == 0)
    {
        RdpgfxClientContext* gfx = (RdpgfxClientContext*)e->pInterface;
        bb_remoteapp_primary_surface_reset(bb, "rdpgfx_channel_connected");
        bb_remoteapp_preferred_window_reset(bb, "rdpgfx_channel_connected");
        if (gfx && bb->context.gdi)
        {
            if (gdi_graphics_pipeline_init(bb->context.gdi, gfx))
            {
                gfx->UpdateWindowFromSurface = bb_rdpgfx_update_window_from_surface;
                debug_log_printf("rdpgfx_callbacks_installed update_window_from_surface=true");
            }
            else
            {
                debug_log_printf("rdpgfx_callbacks_install_failed");
            }
        }
        else
        {
            debug_log_printf("rdpgfx_channel_missing_context gfx=%p gdi=%p",
                             (void*)gfx, bb ? (void*)bb->context.gdi : NULL);
        }
    }
#endif
}

static void bb_channel_disconnected(void* context, const ChannelDisconnectedEventArgs* e)
{
    BbRdpContext* bb = (BbRdpContext*)context;

    if (!bb || !e || !e->name)
        return;

    debug_log_printf("channel_disconnected name=\"%s\"", e->name);
    if (strcmp(e->name, RAIL_SVC_CHANNEL_NAME) == 0)
    {
#if BB_HAS_RDPGFX_CLIENT
        bb_remoteapp_primary_surface_reset(bb, "rail_channel_disconnected");
        bb_remoteapp_preferred_window_reset(bb, "rail_channel_disconnected");
#endif
        if (bb->rail)
            bb->rail->custom = NULL;
        bb->rail = NULL;
        bb->rail_exec_sent = FALSE;
        bb->rail_exec_retry_pending = FALSE;
    }
#if BB_HAS_RDPGFX_CLIENT
    else if (strcmp(e->name, RDPGFX_DVC_CHANNEL_NAME) == 0)
    {
        bb_remoteapp_primary_surface_reset(bb, "rdpgfx_channel_disconnected");
        bb_remoteapp_preferred_window_reset(bb, "rdpgfx_channel_disconnected");
        if (bb->context.gdi && e->pInterface)
        {
            gdi_graphics_pipeline_uninit(bb->context.gdi,
                                         (RdpgfxClientContext*)e->pInterface);
            debug_log_printf("rdpgfx_callbacks_uninstalled");
        }
    }
#endif
}

static BOOL bb_load_static_channel_direct(rdpChannels* channels, rdpSettings* settings,
                                          const char* name, void* data)
{
    PVIRTUALCHANNELENTRYEX entry;
    int rc;

    if (!channels || !settings || !name)
        return FALSE;

    entry = (PVIRTUALCHANNELENTRYEX)freerdp_channels_client_find_static_entry(
        "VirtualChannelEntryEx", name);
    debug_log_printf("channel_static_entry name=\"%s\" entry=%p", name, (void*)entry);
    if (!entry)
        return FALSE;

    rc = freerdp_channels_client_load_ex(channels, settings, entry, data);
    debug_log_printf("channel_static_load name=\"%s\" rc=%d", name, rc);
    return rc == 0 ? TRUE : FALSE;
}

static BOOL bb_load_channels(freerdp* instance)
{
    rdpChannels* channels;
    rdpSettings* settings;
    BbRdpContext* bb;

    debug_log_printf("channel_load_static begin");

    if (!instance || !instance->context)
    {
        debug_log_printf("channel_load_static invalid_context");
        return FALSE;
    }

    bb = (BbRdpContext*)instance->context;
    channels = instance->context->channels;
    settings = instance->context->settings;
    if (!channels || !settings)
    {
        debug_log_printf("channel_load_static missing channels=%p settings=%p",
                         (void*)channels, (void*)settings);
        return FALSE;
    }

    /* FreeRDP's channel dependency resolver requires rdpdr whenever rdpsnd is
     * present.  Besides carrying redirected devices, rdpdr completes the core
     * redirection handshake Windows uses before it starts either rdpsnd
     * transport.  No local devices need to be announced here. */
#if BB_HAS_RDPDR_CLIENT
    if (!bb_load_static_channel_direct(channels, settings, RDPDR_SVC_CHANNEL_NAME, NULL))
    {
        debug_log_printf("rdpdr_channel_load_failed audio_disabled=true");
        return FALSE;
    }
    debug_log_printf("rdpdr_channel_loaded required_by=rdpsnd mcs_channel_count=%u",
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_ChannelCount));
#else
    debug_log_printf("rdpdr_channel_unavailable audio_disabled=true");
    return FALSE;
#endif

    /* Audio playback is optional after its required transport is present: a
     * protocol load failure must not kill the rest of the session. */
    if (bb_rdpsnd_channel_load(channels, settings))
        debug_log_printf("rdpsnd_channel_loaded in_app=true mcs_channel_count=%u",
                         (unsigned int)freerdp_settings_get_uint32(settings,
                                                                   FreeRDP_ChannelCount));
    else
        debug_log_printf("rdpsnd_channel_load_failed audio_disabled=true");

#if BB_HAS_RDPGFX_CLIENT
    /* Always announce dynamic-channel support: Windows 10 servers pick the
     * audio transport from it and never fall back to the static rdpsnd
     * channel for a DVC-less client that claims a modern RDP version.
     * DVC opens we do not handle are simply refused by drdynvc. */
    if (bb_load_static_channel_direct(channels, settings, DRDYNVC_SVC_CHANNEL_NAME,
                                      settings))
        debug_log_printf("drdynvc_channel_loaded always_on=true");
    else
        debug_log_printf("drdynvc_channel_load_failed");

    {
        const char* const audio_dvc[] = { BB_RDPSND_DVC_PLUGIN_NAME };

        if (!freerdp_client_add_dynamic_channel(settings, 1, audio_dvc))
        {
            debug_log_printf("channel_dynamic_add failed name=\"%s\"",
                             BB_RDPSND_DVC_PLUGIN_NAME);
            return FALSE;
        }
        debug_log_printf("channel_dynamic_add name=\"%s\" dynamic_channel_count=%u",
                         BB_RDPSND_DVC_PLUGIN_NAME,
                         (unsigned int)freerdp_settings_get_uint32(
                             settings, FreeRDP_DynamicChannelCount));
    }

    if (freerdp_settings_get_bool(settings, FreeRDP_SupportGraphicsPipeline))
    {
        const char* const rdpgfx_channel[] = { RDPGFX_CHANNEL_NAME };

        if (!freerdp_client_add_dynamic_channel(settings, 1, rdpgfx_channel))
        {
            debug_log_printf("channel_dynamic_add failed name=\"%s\"",
                             RDPGFX_CHANNEL_NAME);
            return FALSE;
        }
        debug_log_printf("channel_dynamic_add name=\"%s\" dynamic_channel_count=%u",
                         RDPGFX_CHANNEL_NAME,
                         (unsigned int)freerdp_settings_get_uint32(
                             settings, FreeRDP_DynamicChannelCount));
    }
#endif

    if (bb->client && bb->client->config.remote_app &&
        bb->client->config.remote_app_program[0])
    {
        if (!bb_load_static_channel_direct(channels, settings, RAIL_SVC_CHANNEL_NAME,
                                           settings))
            return FALSE;
    }

    debug_log_printf("channel_load_static end static_channel_count=%u dynamic_channel_count=%u "
                     "support_dynamic=%s",
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_StaticChannelCount),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_DynamicChannelCount),
                     freerdp_settings_get_bool(settings, FreeRDP_SupportDynamicChannels) ?
                         "true" : "false");
    return TRUE;
}
#endif

static bool apply_tls_compat_settings(rdpSettings* settings, const char* reason)
{
#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
    const char* ciphers;
#else
    (void)reason;
#endif

    if (!settings)
        return false;

    if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, FREERDP_TLS_SECLEVEL_0))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_AllowedTlsCiphers,
                                     RDP_COMPAT_TLS_CIPHERS))
        return false;
    if (!freerdp_settings_set_uint16(settings, FreeRDP_TLSMinVersion,
                                     (UINT16)RDP_TLS12_VERSION_COMPAT))
        return false;
    if (!freerdp_settings_set_uint16(settings, FreeRDP_TLSMaxVersion, 0))
        return false;

#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
    ciphers = freerdp_settings_get_string(settings, FreeRDP_AllowedTlsCiphers);
    debug_log_printf("tls_compat_settings_applied reason=\"%s\" tls_sec_level=%u "
                     "tls_min=0x%04x tls_max=0x%04x ciphers=\"%s\"",
                     reason ? reason : "",
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_TlsSecLevel),
                     (unsigned int)freerdp_settings_get_uint16(settings,
                                                               FreeRDP_TLSMinVersion),
                     (unsigned int)freerdp_settings_get_uint16(settings,
                                                               FreeRDP_TLSMaxVersion),
                     ciphers ? ciphers : "");
#endif
    return true;
}

static BOOL bb_pre_connect(freerdp* instance)
{
    rdpSettings* settings;
    BbRdpContext* bb;

    if (!instance || !instance->context)
        return FALSE;

    settings = instance->context->settings;
    bb = (BbRdpContext*)instance->context;
    debug_log_printf("bb_pre_connect");
    if (!apply_tls_compat_settings(settings, "pre_connect"))
        return FALSE;
#if BB_HAS_RAIL_CLIENT
    /* Always load audio and the graphics DVC. Windows 10 only enables its
     * modern audio selection/fallback path after the client has completed
     * the RDPGFX capability exchange; setting the early flag alone leaves
     * the session classified as RDP 7.1 or older. RAIL stays RemoteApp-only. */
    instance->LoadChannels = bb_load_channels;
    {
        int rc;

        if (freerdp_register_addin_provider(bb_rdpsnd_addin_provider, 0) !=
            CHANNEL_RC_OK)
        {
            debug_log_printf("channel_register_addin_provider failed");
            return FALSE;
        }

        rc = PubSub_SubscribeChannelConnected(instance->context->pubSub,
                                               bb_channel_connected);
        if (rc != CHANNEL_RC_OK)
        {
            debug_log_printf("channel_subscribe_connected failed rc=%d", rc);
            return FALSE;
        }

        rc = PubSub_SubscribeChannelDisconnected(instance->context->pubSub,
                                                  bb_channel_disconnected);
        if (rc != CHANNEL_RC_OK)
        {
            debug_log_printf("channel_subscribe_disconnected failed rc=%d", rc);
            return FALSE;
        }

        debug_log_printf("channel_events_subscribed rdpgfx_always=true");
    }
    if (bb && bb->client && bb->client->config.remote_app &&
        bb->client->config.remote_app_program[0])
    {
#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
        void* direct_entry;
        void* provider_entry;
#if BB_HAS_RDPGFX_CLIENT
        void* drdynvc_entry;
        void* rdpgfx_provider_entry;
#endif
#endif

#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
        direct_entry = freerdp_channels_client_find_static_entry("VirtualChannelEntryEx",
                                                                 RAIL_SVC_CHANNEL_NAME);
        provider_entry = (void*)freerdp_channels_load_static_addin_entry(
            RAIL_SVC_CHANNEL_NAME, NULL, NULL,
            FREERDP_ADDIN_CHANNEL_STATIC | FREERDP_ADDIN_CHANNEL_ENTRYEX);
        debug_log_printf("rail_static_entry_check direct=%p provider=%p",
                         direct_entry, provider_entry);
#if BB_HAS_RDPGFX_CLIENT
        drdynvc_entry = freerdp_channels_client_find_static_entry("VirtualChannelEntryEx",
                                                                  DRDYNVC_SVC_CHANNEL_NAME);
        rdpgfx_provider_entry = (void*)freerdp_channels_load_static_addin_entry(
            RDPGFX_CHANNEL_NAME, NULL, NULL, FREERDP_ADDIN_CHANNEL_DYNAMIC);
        debug_log_printf("gfx_static_entry_check drdynvc=%p rdpgfx_provider=%p",
                         drdynvc_entry, rdpgfx_provider_entry);
#endif
#endif

        debug_log_printf("rail_pre_connect enabled");
    }
#else
    if (bb && bb->client && bb->client->config.remote_app)
        debug_log_printf("rail_pre_connect unavailable: FreeRDP client channels not built");
#endif
    if (!freerdp_settings_set_bool(settings, FreeRDP_CertificateCallbackPreferPEM, TRUE))
        return FALSE;
    /* Match the OS tuple used by the macOS Windows App. Windows 10's RDP
     * server uses this CS_CORE identity to enable the audio redirection
     * path (AUDIO_PLAYBACK_DVC with a static rdpsnd fallback). Advertising
     * UNIX/NATIVE_XSERVER leaves both transports unopened. */
    if (!freerdp_settings_set_uint32(settings, FreeRDP_OsMajorType, OSMAJORTYPE_OSX))
        return FALSE;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_OsMinorType,
                                     OSMINORTYPE_UNSPECIFIED))
        return FALSE;

    return TRUE;
}

static BOOL bb_post_connect(freerdp* instance)
{
    BbRdpContext* bb = bb_context(instance);
    rdpContext* context;

    debug_log_printf("bb_post_connect");

    if (!bb)
        return FALSE;

    if (!gdi_init(instance, PIXEL_FORMAT_RGBA32))
        return FALSE;

    context = instance->context;
    context->update->BeginPaint = bb_begin_paint;
    context->update->EndPaint = bb_end_paint;
    context->update->DesktopResize = bb_desktop_resize;
    context->update->PlaySound = bb_play_sound;
    context->update->SetKeyboardIndicators = bb_keyboard_indicators;
    context->update->SetKeyboardImeStatus = bb_keyboard_ime;
#if BB_HAS_RAIL_CLIENT
    if (bb->client && bb->client->config.remote_app &&
        bb->client->config.remote_app_program[0] &&
        context->update->window)
    {
        context->update->window->WindowCreate = bb_rail_window_state;
        context->update->window->WindowUpdate = bb_rail_window_state;
        context->update->window->WindowDelete = bb_rail_window_delete;
        context->update->window->MonitoredDesktop = bb_rail_monitored_desktop;
        context->update->window->NonMonitoredDesktop = bb_rail_non_monitored_desktop;
        debug_log_printf("rail_window_callbacks installed create=true update=true delete=true "
                         "monitored=true non_monitored=true");
    }
#endif

    debug_log_printf("post_connect mcs_channel_count=%u audio_playback=%s",
                     (unsigned int)freerdp_settings_get_uint32(
                         context->settings, FreeRDP_ChannelCount),
                     freerdp_settings_get_bool(context->settings, FreeRDP_AudioPlayback) ?
                         "true" : "false");

    set_client_status(bb->client, RDP_CLIENT_STATE_CONNECTED, "Connected");
    return TRUE;
}

static void bb_post_disconnect(freerdp* instance)
{
    debug_log_printf("bb_post_disconnect");

    if (!instance || !instance->context)
        return;

    if (instance->context->gdi)
        gdi_free(instance);
}

static BOOL bb_authenticate(freerdp* instance, char** username, char** password,
                            char** domain, rdp_auth_reason reason)
{
    BbRdpContext* bb = bb_context(instance);
    RdpClient* client;
    char* next_username;
    char* next_password;
    char* next_domain;

    (void)reason;

    debug_log_printf("bb_authenticate reason=%d user=\"%s\" domain=\"%s\" password_set=%s",
                     (int)reason, bb && bb->client ? bb->client->config.username : "",
                     bb && bb->client ? bb->client->config.domain : "",
                     (bb && bb->client && bb->client->config.password[0]) ? "yes" : "no");

    if (!bb || !bb->client || !username || !password || !domain)
        return FALSE;

    client = bb->client;

    next_username = duplicate_string(client->config.username);
    next_password = duplicate_string(client->config.password);
    next_domain = duplicate_string(client->config.domain);
    if (!next_username || !next_password || !next_domain)
    {
        free(next_username);
        free(next_password);
        free(next_domain);
        return FALSE;
    }

    free(*username);
    free(*password);
    free(*domain);

    *username = next_username;
    *password = next_password;
    *domain = next_domain;
    return TRUE;
}

static DWORD bb_verify_certificate(freerdp* instance, const char* host, UINT16 port,
                                   const char* common_name, const char* subject,
                                   const char* issuer, const char* fingerprint, DWORD flags)
{
    BbRdpContext* bb = bb_context(instance);

    (void)common_name;
    (void)subject;
    (void)issuer;
    (void)fingerprint;
    (void)flags;

    if (bb && bb->client)
        set_client_status(bb->client, RDP_CLIENT_STATE_CONNECTING,
                          "Accepting certificate for %s:%u", host ? host : "server", port);

    debug_log_printf("bb_verify_certificate host=\"%s\" port=%u cn=\"%s\" subject=\"%s\" "
                     "issuer=\"%s\" fingerprint=\"%s\" flags=0x%08x",
                     host ? host : "", port, common_name ? common_name : "",
                     subject ? subject : "", issuer ? issuer : "",
                     fingerprint ? fingerprint : "", (unsigned int)flags);

    return 2;
}

static DWORD bb_verify_changed_certificate(freerdp* instance, const char* host, UINT16 port,
                                           const char* common_name, const char* subject,
                                           const char* issuer, const char* new_fingerprint,
                                           const char* old_subject, const char* old_issuer,
                                           const char* old_fingerprint, DWORD flags)
{
    (void)common_name;
    (void)subject;
    (void)issuer;
    (void)new_fingerprint;
    (void)old_subject;
    (void)old_issuer;
    (void)old_fingerprint;
    return bb_verify_certificate(instance, host, port, common_name, subject, issuer,
                                 new_fingerprint, flags);
}

static int bb_logon_error_info(freerdp* instance, UINT32 data, UINT32 type)
{
    BbRdpContext* bb = bb_context(instance);
    const char* data_text = freerdp_get_logon_error_info_data(data);
    const char* type_text = freerdp_get_logon_error_info_type(type);

    if (bb && bb->client)
    {
        if (type == LOGON_MSG_RECONNECT_OPTIONS || type == LOGON_MSG_BUMP_OPTIONS)
        {
#if BB_HAS_RAIL_CLIENT
            if (bb->client->config.remote_app &&
                bb_remoteapp_logon_type_is_reconnect_selection(type))
            {
                bb_remoteapp_block_session_selection(bb, "logon_error_info",
                                                     data, type);
            }
            else if (bb->client->config.remote_app &&
                     bb_remoteapp_logon_type_is_active_handoff(type))
            {
                bb->rail_active_session_handoff_seen = TRUE;
                set_client_status_text(bb->client, "Windows active session handoff");
                debug_log_printf("remoteapp_active_session_handoff data=0x%08x "
                                 "type=0x%08x abort=false "
                                 "hint=\"allow console session takeover\"",
                                 data, type);
            }
            else
#endif
            set_client_status_text(bb->client, "Windows session selection required");
        }
        else
            set_client_status_text(bb->client, "Logon notice: %s [%s]",
                                   data_text ? data_text : "UNKNOWN",
                                   type_text ? type_text : "UNKNOWN");
    }

    debug_log_printf("bb_logon_error_info data=%u(0x%08x:%s) type=%u(0x%08x:%s) "
                     "user=\"%s\" domain=\"%s\" password_set=%s remote_app=%s program=\"%s\"",
                     data, data, data_text ? data_text : "UNKNOWN",
                     type, type, type_text ? type_text : "UNKNOWN",
                     bb && bb->client ? bb->client->config.username : "",
                     bb && bb->client ? bb->client->config.domain : "",
                     (bb && bb->client && bb->client->config.password[0]) ? "yes" : "no",
                     (bb && bb->client && bb->client->config.remote_app) ? "yes" : "no",
                     bb && bb->client ? bb->client->config.remote_app_program : "");

    return 1;
}

#if defined(VARIANT_g) || !defined(QT_NO_DEBUG)
static const char* bool_text(BOOL value)
{
    return value ? "true" : "false";
}

static void debug_log_configured_settings(const RdpClient* client, const freerdp* instance)
{
    const rdpSettings* settings;
    const char* ciphers;

    if (!client || !instance || !instance->context)
        return;

    settings = instance->context->settings;
    ciphers = freerdp_settings_get_string(settings, FreeRDP_AllowedTlsCiphers);

    debug_log_printf("rdp_config host=\"%s\" port=%d username=\"%s\" domain=\"%s\" "
                     "password_set=%s size=%dx%d scale=%d alt_shell_set=%s workdir_set=%s "
                     "remote_app=%s rail_compiled=%s rdpgfx_compiled=%s",
                     client->config.host, client->config.port, client->config.username,
                     client->config.domain, client->config.password[0] ? "yes" : "no",
                     client->config.width, client->config.height, client->config.scale,
                     client->config.alternate_shell[0] ? "yes" : "no",
                     client->config.shell_working_directory[0] ? "yes" : "no",
                     client->config.remote_app ? "yes" : "no",
                     BB_HAS_RAIL_CLIENT ? "yes" : "no",
                     BB_HAS_RDPGFX_CLIENT ? "yes" : "no");
    if (client->config.alternate_shell[0] || client->config.shell_working_directory[0])
    {
        debug_log_printf("rdp_shell alternate=\"%s\" workdir=\"%s\"",
                         client->config.alternate_shell,
                         client->config.shell_working_directory);
    }
    if (client->config.remote_app)
    {
        debug_log_printf("rdp_remoteapp program=\"%s\" name=\"%s\" cmdline=\"%s\" file=\"%s\" "
                         "workdir=\"%s\" expand_cmdline=%u expand_workdir=%u "
                         "disable_caps_check=%s static_channel_count=%u dynamic_channel_count=%u "
                         "support_dynamic=%s",
                         client->config.remote_app_program,
                         client->config.remote_app_name,
                         client->config.remote_app_cmdline,
                         client->config.remote_app_file,
                         client->config.remote_app_working_dir,
                         client->config.remote_app_expand_cmdline,
                         client->config.remote_app_expand_working_dir,
                         client->config.remote_app_disable_caps_check ? "yes" : "no",
                         (unsigned int)freerdp_settings_get_uint32(settings,
                                                                   FreeRDP_StaticChannelCount),
                         (unsigned int)freerdp_settings_get_uint32(settings,
                                                                   FreeRDP_DynamicChannelCount),
                         bool_text(freerdp_settings_get_bool(settings,
                                                             FreeRDP_SupportDynamicChannels)));
        debug_log_printf("rdp_remoteapp_caps hidef=%s langbar=%s support_level=0x%08x "
                         "support_mask=0x%08x support_dynamic=%s",
                         bool_text(freerdp_settings_get_bool(settings, FreeRDP_HiDefRemoteApp)),
                         bool_text(freerdp_settings_get_bool(
                             settings, FreeRDP_RemoteAppLanguageBarSupported)),
                         (unsigned int)freerdp_settings_get_uint32(
                             settings, FreeRDP_RemoteApplicationSupportLevel),
                         (unsigned int)freerdp_settings_get_uint32(
                             settings, FreeRDP_RemoteApplicationSupportMask),
                         bool_text(freerdp_settings_get_bool(settings,
                                                             FreeRDP_SupportDynamicChannels)));
    }
    debug_log_printf("rdp_display desktop_scale=%u device_scale=%u keyboard_layout=0x%08x "
                     "keyboard_type=%u keyboard_subtype=%u keyboard_function_keys=%u",
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_DesktopScaleFactor),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_DeviceScaleFactor),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_KeyboardLayout),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_KeyboardType),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_KeyboardSubType),
                     (unsigned int)freerdp_settings_get_uint32(settings,
                                                               FreeRDP_KeyboardFunctionKey));
    debug_log_printf("rdp_graphics support_graphics_pipeline=%s remote_fx=%s gfx_thin=%s "
                     "gfx_small_cache=%s gfx_progressive=%s gfx_progressive_v2=%s "
                     "gfx_h264=%s gfx_avc444=%s gfx_avc444_v2=%s gfx_planar=%s "
                     "gfx_suspend_frame_ack=%s gfx_qoe_ack=%s gfx_av1=%s",
                     bool_text(freerdp_settings_get_bool(settings,
                                                         FreeRDP_SupportGraphicsPipeline)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_RemoteFxCodec)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxThinClient)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxSmallCache)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxProgressive)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxProgressiveV2)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxH264)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxAVC444)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxAVC444v2)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxPlanar)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxSuspendFrameAck)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxSendQoeAck)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_GfxCodecAV1)));
    debug_log_printf("rdp_session auto_reconnect=%s auto_reconnect_max=%u "
                     "network_auto_detect=%s support_multitransport=%s",
                     bool_text(freerdp_settings_get_bool(settings,
                                                         FreeRDP_AutoReconnectionEnabled)),
                     (unsigned int)freerdp_settings_get_uint32(
                         settings, FreeRDP_AutoReconnectMaxRetries),
                     bool_text(freerdp_settings_get_bool(settings,
                                                         FreeRDP_NetworkAutoDetect)),
                     bool_text(freerdp_settings_get_bool(settings,
                                                         FreeRDP_SupportMultitransport)));
    debug_log_printf("rdp_security negotiate=%s nla=%s tls=%s rdp=%s rdstls=%s aad=%s ext=%s "
                     "ignore_cert=%s auto_accept_cert=%s tls_sec_level=%u tls_min=0x%04x "
                     "tls_max=0x%04x ciphers=\"%s\"",
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_NegotiateSecurityLayer)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_NlaSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_TlsSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_RdpSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_RdstlsSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_AadSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_ExtSecurity)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_IgnoreCertificate)),
                     bool_text(freerdp_settings_get_bool(settings, FreeRDP_AutoAcceptCertificate)),
                     (unsigned int)freerdp_settings_get_uint32(settings, FreeRDP_TlsSecLevel),
                     (unsigned int)freerdp_settings_get_uint16(settings, FreeRDP_TLSMinVersion),
                     (unsigned int)freerdp_settings_get_uint16(settings, FreeRDP_TLSMaxVersion),
                     ciphers ? ciphers : "");
}
#else
#define debug_log_configured_settings(client, instance) ((void)0)
#endif

static bool configure_settings(RdpClient* client, freerdp* instance)
{
    rdpSettings* settings = instance->context->settings;
#if BB_HAS_RDPGFX_CLIENT
    const BOOL remote_app_gfx =
        (client && client->config.remote_app && client->config.remote_app_program[0]) ? TRUE : FALSE;
#else
    const BOOL remote_app_gfx = FALSE;
#endif

    if (!freerdp_settings_set_string(settings, FreeRDP_ServerHostname, client->config.host))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_ServerPort, (UINT32)client->config.port))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_UserSpecifiedServerName,
                                     client->config.host))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_TargetNetAddress,
                                     client->config.host))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_CertificateName,
                                     client->config.host))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_Username, client->config.username))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_Domain, client->config.domain))
        return false;
    if (!freerdp_settings_set_string(settings, FreeRDP_Password, client->config.password))
        return false;
    if (client->config.alternate_shell[0] &&
        !freerdp_settings_set_string(settings, FreeRDP_AlternateShell,
                                     client->config.alternate_shell))
        return false;
    if (client->config.shell_working_directory[0] &&
        !freerdp_settings_set_string(settings, FreeRDP_ShellWorkingDirectory,
                                     client->config.shell_working_directory))
        return false;
    if (client->config.remote_app && client->config.remote_app_program[0])
    {
        const char* remote_workdir = client->config.remote_app_working_dir[0] ?
                                         client->config.remote_app_working_dir :
                                         client->config.shell_working_directory;
        const char* effective_alternate_shell = client->config.alternate_shell[0] ?
                                                    client->config.alternate_shell :
                                                    RDP_REMOTEAPP_DEFAULT_ALTERNATE_SHELL;

#if !BB_HAS_RAIL_CLIENT
        debug_log_printf("rdp_remoteapp_unavailable: RAIL client channel not built");
        set_client_status(client, RDP_CLIENT_STATE_FAILED,
                          "RemoteApp requires RAIL support in this build");
        return false;
#endif

        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteApplicationMode, TRUE))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_HiDefRemoteApp, remote_app_gfx))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteAppLanguageBarSupported, FALSE))
            return false;
        if (!freerdp_settings_set_string(settings, FreeRDP_AlternateShell,
                                         effective_alternate_shell))
            return false;
        if (!freerdp_settings_set_uint32(settings, FreeRDP_RemoteApplicationSupportMask,
                                         RDP_REMOTEAPP_SUPPORT_FLAGS))
            return false;
        if (!freerdp_settings_set_uint32(settings, FreeRDP_RemoteApplicationSupportLevel,
                                         RDP_REMOTEAPP_SUPPORT_FLAGS))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_DisableRemoteAppCapsCheck,
                                       client->config.remote_app_disable_caps_check ? TRUE : FALSE))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_Workarea, TRUE))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_DisableWallpaper, TRUE))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_DisableFullWindowDrag, TRUE))
            return false;
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportDynamicChannels, remote_app_gfx))
            return false;
        if (!freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationProgram,
                                         client->config.remote_app_program))
            return false;
        if (client->config.remote_app_name[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationName,
                                         client->config.remote_app_name))
            return false;
        if (client->config.remote_app_cmdline[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationCmdLine,
                                         client->config.remote_app_cmdline))
            return false;
        if (client->config.remote_app_file[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationFile,
                                         client->config.remote_app_file))
            return false;
        if (client->config.remote_app_icon[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationIcon,
                                         client->config.remote_app_icon))
            return false;
        if (client->config.remote_app_guid[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationGuid,
                                         client->config.remote_app_guid))
            return false;
        if (remote_workdir[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_RemoteApplicationWorkingDir,
                                         remote_workdir))
            return false;
        if (remote_workdir[0] &&
            !freerdp_settings_set_string(settings, FreeRDP_ShellWorkingDirectory,
                                         remote_workdir))
            return false;
        if (!freerdp_settings_set_uint32(settings, FreeRDP_RemoteApplicationExpandCmdLine,
                                         (UINT32)client->config.remote_app_expand_cmdline))
            return false;
        if (!freerdp_settings_set_uint32(settings, FreeRDP_RemoteApplicationExpandWorkingDir,
                                         (UINT32)client->config.remote_app_expand_working_dir))
            return false;
        debug_log_printf("rdp_remoteapp_shell alternate=\"%s\" default=%s workdir=\"%s\" "
                         "langbar=false support_flags=0x%08x",
                         effective_alternate_shell,
                         client->config.alternate_shell[0] ? "false" : "true",
                         remote_workdir,
                         (unsigned int)RDP_REMOTEAPP_SUPPORT_FLAGS);
#if BB_HAS_RAIL_CLIENT
        debug_log_printf("rail_addin_loader_scheduled rdpgfx_compiled=%s remote_app_gfx=%s",
                         BB_HAS_RDPGFX_CLIENT ? "yes" : "no",
                         remote_app_gfx ? "true" : "false");
#else
        debug_log_printf("rail_static_channel_unavailable: FreeRDP client channels not built");
#endif
    }
    else if (client->config.remote_app)
    {
        debug_log_printf("rdp_remoteapp_ignored: missing remoteapplicationprogram");
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_AutoLogonEnabled, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_PromptForCredentials, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_AudioPlayback, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_DeviceRedirection, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteConsoleAudio, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_SupportDynamicChannels, TRUE))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, (UINT32)client->config.width))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, (UINT32)client->config.height))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor,
                                     (UINT32)client->config.scale))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor, 100))
        return false;
    if (!freerdp_settings_set_uint64(settings, FreeRDP_MonitorOverrideFlags,
                                     freerdp_settings_get_uint64(settings,
                                                                 FreeRDP_MonitorOverrideFlags) |
                                         FREERDP_MONITOR_OVERRIDE_DESKTOP_SCALE))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_KeyboardLayout,
                                     (UINT32)KBD_KOREAN_INPUT_SYSTEM_IME_2000))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_KeyboardType,
                                     (UINT32)WINPR_KBD_TYPE_KOREAN))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_KeyboardSubType, 0))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_KeyboardFunctionKey, 12))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayEnabled, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_AutoReconnectionEnabled, FALSE))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_AutoReconnectMaxRetries, 0))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_NegotiateSecurityLayer, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_NlaSecurity, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_TlsSecurity, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RdpSecurity, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RdstlsSecurity, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_AadSecurity, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_ExtSecurity, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_IgnoreCertificate, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_AutoAcceptCertificate, TRUE))
        return false;
    if (!apply_tls_compat_settings(settings, "configure"))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_SoftwareGdi, TRUE))
        return false;
    /* Always advertise and load the graphics pipeline.  The bundled FreeRDP
     * now includes the OpenH264 decoder, so AVC420 and AVC444 can be
     * advertised honestly.  FreeRDP omits every RDPGFX 10.x capability when
     * H264 is enabled without AVC444, leaving Windows on the 8.1/AVC mode 0
     * path that never opens remote audio for this client. */
    if (!freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxThinClient, remote_app_gfx))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxSmallCache, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxProgressive, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxProgressiveV2, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxH264, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444v2, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxPlanar, remote_app_gfx))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxSuspendFrameAck, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxSendQoeAck, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_GfxCodecAV1, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_NetworkAutoDetect, TRUE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_SupportMultitransport, FALSE))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_TcpConnectTimeout,
                                     RDP_TCP_CONNECT_TIMEOUT_MS))
        return false;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_TcpAckTimeout,
                                     RDP_TCP_ACK_TIMEOUT_MS))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RedirectClipboard, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RedirectDrives, FALSE))
        return false;
    if (!freerdp_settings_set_bool(settings, FreeRDP_RedirectPrinters, FALSE))
        return false;

    return true;
}

static void cleanup_instance(RdpClient* client, freerdp* instance)
{
    if (!instance)
        return;

    pthread_mutex_lock(&client->instance_mutex);
    if (client->instance == instance)
        client->instance = NULL;
    pthread_mutex_unlock(&client->instance_mutex);

    if (instance->context)
        freerdp_context_free(instance);
    freerdp_free(instance);
}

static void* rdp_thread_proc(void* arg)
{
    RdpClient* client = (RdpClient*)arg;
    freerdp* instance = NULL;
    BOOL connected = FALSE;
    DWORD result = 0;
    int external_sockfd = -1;
    char external_tcp_status[160] = "";

    set_client_status(client, RDP_CLIENT_STATE_CONNECTING, "Preparing FreeRDP");
    debug_log_printf("rdp_thread_start");

    instance = freerdp_new();
    if (!instance)
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "freerdp_new failed");
        finish_thread(client);
        return NULL;
    }

    instance->ContextSize = sizeof(BbRdpContext);
    instance->PreConnect = bb_pre_connect;
    instance->PostConnect = bb_post_connect;
    instance->PostDisconnect = bb_post_disconnect;
    instance->AuthenticateEx = bb_authenticate;
    instance->VerifyCertificateEx = bb_verify_certificate;
    instance->VerifyChangedCertificateEx = bb_verify_changed_certificate;
    instance->LogonErrorInfo = bb_logon_error_info;

    if (!freerdp_context_new(instance))
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "freerdp_context_new failed");
        cleanup_instance(client, instance);
        finish_thread(client);
        return NULL;
    }

    {
        BbRdpContext* bb = (BbRdpContext*)instance->context;
        bb->client = client;
#if BB_HAS_RAIL_CLIENT
        bb->rail_session_selection_seen = FALSE;
        bb->rail_session_selection_blocked = FALSE;
        bb->rail_active_session_handoff_seen = FALSE;
#endif
    }

    pthread_mutex_lock(&client->instance_mutex);
    client->instance = instance;
    pthread_mutex_unlock(&client->instance_mutex);

    if (!configure_settings(client, instance))
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "Could not configure FreeRDP settings");
        cleanup_instance(client, instance);
        finish_thread(client);
        return NULL;
    }

    debug_log_configured_settings(client, instance);

    external_sockfd =
        tcp_connect_external_socket(client->config.host, client->config.port,
                                    RDP_TCP_CONNECT_TIMEOUT_MS,
                                    external_tcp_status,
                                    sizeof(external_tcp_status));
    if (external_sockfd >= 0)
    {
        if (!freerdp_settings_set_string(instance->context->settings,
                                         FreeRDP_ServerHostname, "|") ||
            !freerdp_settings_set_uint32(instance->context->settings,
                                         FreeRDP_ServerPort,
                                         (UINT32)external_sockfd))
        {
            debug_log_printf("freerdp_external_socket_settings_failed fd=%d",
                             external_sockfd);
            close(external_sockfd);
            set_client_status(client, RDP_CLIENT_STATE_FAILED,
                              "Could not configure FreeRDP external socket");
            cleanup_instance(client, instance);
            finish_thread(client);
            return NULL;
        }

        debug_log_printf("freerdp_external_socket enabled fd=%d original_endpoint=\"%s:%d\" status=\"%s\"",
                         external_sockfd, client->config.host, client->config.port,
                         external_tcp_status);
    }
    else
    {
        debug_log_printf("freerdp_external_socket unavailable original_endpoint=\"%s:%d\" status=\"%s\"",
                         client->config.host, client->config.port,
                         external_tcp_status);
    }

    if (!apply_tls_compat_settings(instance->context->settings, "before_connect"))
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED,
                          "Could not configure FreeRDP TLS settings");
        cleanup_instance(client, instance);
        finish_thread(client);
        return NULL;
    }

    debug_log_configured_settings(client, instance);

    set_client_status(client, RDP_CLIENT_STATE_CONNECTING, "Connecting to %s:%d",
                      client->config.host, client->config.port);
    debug_log_printf("freerdp_connect begin");

    connected = freerdp_connect(instance);
    if (!connected)
    {
        UINT32 selected_protocol;
        UINT32 negotiation_flags;
        char tcp_diag_status[160] = "";
        bool tcp_diag_succeeded = false;

        result = freerdp_get_last_error(instance->context);
        selected_protocol = freerdp_settings_get_uint32(instance->context->settings,
                                                        FreeRDP_SelectedProtocol);
        negotiation_flags = freerdp_settings_get_uint32(instance->context->settings,
                                                        FreeRDP_NegotiationFlags);
        debug_log_printf("freerdp_connect failed last_error=0x%08x text=\"%s\" "
                         "selected_protocol=0x%08x negotiation_flags=0x%08x",
                         (unsigned int)result, freerdp_get_last_error_string(result),
                         (unsigned int)selected_protocol, (unsigned int)negotiation_flags);
        debug_log_openssl_errors();

        if (result == FREERDP_ERROR_CONNECT_FAILED && selected_protocol == 0 &&
            negotiation_flags == 0)
        {
            tcp_diag_succeeded =
                tcp_diag_probe_after_failure(client->config.host, client->config.port,
                                             RDP_TCP_DIAG_TIMEOUT_MS,
                                             tcp_diag_status, sizeof(tcp_diag_status));
            debug_log_printf("freerdp_connect tcp_diag_result success=%s status=\"%s\"",
                             tcp_diag_succeeded ? "true" : "false", tcp_diag_status);
            (void)tcp_diag_succeeded;
        }

        if (tcp_diag_status[0])
            set_client_status(client, RDP_CLIENT_STATE_FAILED,
                              "Connection failed: 0x%08x %s (%s)",
                              (unsigned int)result,
                              freerdp_get_last_error_string(result), tcp_diag_status);
        else
            set_client_status(client, RDP_CLIENT_STATE_FAILED,
                              "Connection failed: 0x%08x %s", (unsigned int)result,
                              freerdp_get_last_error_string(result));
        cleanup_instance(client, instance);
        finish_thread(client);
        return NULL;
    }

    debug_log_printf("freerdp_connect success selected_protocol=0x%08x",
                     (unsigned int)freerdp_settings_get_uint32(instance->context->settings,
                                                               FreeRDP_SelectedProtocol));

    while (!freerdp_shall_disconnect_context(instance->context))
    {
        HANDLE handles[MAXIMUM_WAIT_OBJECTS] = { 0 };
        DWORD count;
        DWORD rdp_handle_count;
        DWORD wait_status;
        bool stop_requested;

        pthread_mutex_lock(&client->mutex);
        stop_requested = client->stop_requested;
        pthread_mutex_unlock(&client->mutex);

        if (stop_requested)
        {
            drain_input_queue(client, instance);
            break;
        }

        count = freerdp_get_event_handles(instance->context, handles, ARRAYSIZE(handles));
        if (count == 0)
        {
            set_client_status(client, RDP_CLIENT_STATE_FAILED, "freerdp_get_event_handles failed");
            break;
        }

        rdp_handle_count = count;
        if (client->input_event && count < ARRAYSIZE(handles))
            handles[count++] = client->input_event;

        wait_status = WaitForMultipleObjects(count, handles, FALSE, 100);
        if (wait_status == WAIT_TIMEOUT)
        {
#if BB_HAS_RAIL_CLIENT
            bb_rail_process_pending_retry(instance);
#endif
            continue;
        }

        if (wait_status == WAIT_FAILED)
        {
            set_client_status(client, RDP_CLIENT_STATE_FAILED, "WaitForMultipleObjects failed");
            break;
        }

        drain_input_queue(client, instance);
#if BB_HAS_RAIL_CLIENT
        bb_rail_process_pending_retry(instance);
#endif

        if (wait_status >= WAIT_OBJECT_0 + rdp_handle_count)
            continue;

        if (!freerdp_check_event_handles(instance->context))
        {
            result = freerdp_get_last_error(instance->context);
            debug_log_printf("freerdp_check_event_handles failed last_error=0x%08x text=\"%s\"",
                             (unsigned int)result, freerdp_get_last_error_string(result));
            if (result == FREERDP_ERROR_SUCCESS)
                set_client_status(client, RDP_CLIENT_STATE_DISCONNECTED, "Disconnected");
            else
                set_client_status(client, RDP_CLIENT_STATE_FAILED,
                                  "RDP event failed: 0x%08x %s", (unsigned int)result,
                                  freerdp_get_last_error_string(result));
            break;
        }
    }

    {
        bool stop_requested = false;
        const UINT32 last_error = freerdp_get_last_error(instance->context);
        const UINT32 error_info = freerdp_error_info(instance);
        const int disconnect_ultimatum =
            freerdp_get_disconnect_ultimatum(instance->context);
        const BOOL shall_disconnect =
            freerdp_shall_disconnect_context(instance->context);

        pthread_mutex_lock(&client->mutex);
        stop_requested = client->stop_requested;
        pthread_mutex_unlock(&client->mutex);

        debug_log_printf("rdp_loop_exit stop_requested=%s shall_disconnect=%s "
                         "last_error=0x%08x text=\"%s\" error_info=0x%08x "
                         "disconnect_ultimatum=%d reason=\"%s\" remote_app=%s",
                         stop_requested ? "true" : "false",
                         shall_disconnect ? "true" : "false",
                         (unsigned int)last_error,
                         freerdp_get_last_error_string(last_error),
                         (unsigned int)error_info, disconnect_ultimatum,
                         freerdp_disconnect_reason_string(disconnect_ultimatum),
                         client->config.remote_app ? "true" : "false");
        (void)disconnect_ultimatum;
        (void)shall_disconnect;

        if (!stop_requested && client->config.remote_app &&
            (error_info == ERRINFO_RPC_INITIATED_DISCONNECT ||
             error_info == ERRINFO_RPC_INITIATED_DISCONNECT_BY_USER ||
             error_info == ERRINFO_LOGOFF_BY_USER ||
             last_error == FREERDP_ERROR_RPC_INITIATED_DISCONNECT ||
             last_error == FREERDP_ERROR_RPC_INITIATED_DISCONNECT_BY_USER ||
             last_error == FREERDP_ERROR_LOGOFF_BY_USER))
        {
            set_client_status(client, RDP_CLIENT_STATE_DISCONNECTED, "RemoteApp closed");
        }
    }

    freerdp_disconnect(instance);
    debug_log_printf("freerdp_disconnect complete");

    pthread_mutex_lock(&client->mutex);
    if (client->state == RDP_CLIENT_STATE_CONNECTED || client->state == RDP_CLIENT_STATE_CONNECTING)
        client->state = RDP_CLIENT_STATE_DISCONNECTED;
    if (client->status[0] == '\0' || client->state == RDP_CLIENT_STATE_DISCONNECTED)
        snprintf(client->status, sizeof(client->status), "Disconnected");
    pthread_mutex_unlock(&client->mutex);

    cleanup_instance(client, instance);
    finish_thread(client);
    debug_log_printf("rdp_thread_exit");
    return NULL;
}
#endif

bool rdp_client_start(RdpClient* client, const RdpClientConfig* config)
{
    if (!client || !config)
        return false;

    debug_logging_configure();
    debug_log_printf("rdp_client_start requested host=\"%s\" port=%d username=\"%s\" "
                     "domain=\"%s\" password_set=%s size=%dx%d scale=%d",
                     config->host, config->port, config->username, config->domain,
                     config->password[0] ? "yes" : "no", config->width, config->height,
                     config->scale);

    rdp_client_stop(client);

    pthread_mutex_lock(&client->mutex);
    clear_frame_locked(client);
#ifdef WITH_FREERDP
    clear_input_queue_locked(client);
#endif
    client->config = *config;
    client->stop_requested = false;
    client->thread_exited = false;
    client->state = RDP_CLIENT_STATE_CONNECTING;
    snprintf(client->status, sizeof(client->status), "Starting");
    pthread_mutex_unlock(&client->mutex);

#ifdef WITH_FREERDP
    if (pthread_create(&client->thread, NULL, rdp_thread_proc, client) != 0)
    {
        set_client_status(client, RDP_CLIENT_STATE_FAILED, "pthread_create failed");
        clear_client_config(client);
        return false;
    }

    pthread_mutex_lock(&client->mutex);
    client->thread_started = true;
    pthread_mutex_unlock(&client->mutex);
    return true;
#else
    set_client_status(client, RDP_CLIENT_STATE_FAILED,
                      "Built without FreeRDP. Rebuild with USE_FREERDP=1 and FREERDP_INSTALL set.");
    clear_client_config(client);
    return false;
#endif
}

void rdp_client_request_stop(RdpClient* client)
{
#ifdef WITH_FREERDP
    freerdp* instance = NULL;
#endif

    if (!client)
        return;

    pthread_mutex_lock(&client->mutex);
    client->stop_requested = true;
#ifdef WITH_FREERDP
    if (client->input_event)
        SetEvent(client->input_event);
#endif
    pthread_mutex_unlock(&client->mutex);

#ifdef WITH_FREERDP
    pthread_mutex_lock(&client->instance_mutex);
    instance = client->instance;
    if (instance && instance->context)
        freerdp_abort_connect_context(instance->context);
    pthread_mutex_unlock(&client->instance_mutex);
#endif
}

bool rdp_client_try_join(RdpClient* client)
{
    bool should_join = false;
    bool thread_started = false;

    if (!client)
        return true;

    pthread_mutex_lock(&client->mutex);
    thread_started = client->thread_started;
    should_join = thread_started && client->thread_exited;
    pthread_mutex_unlock(&client->mutex);

    if (!thread_started)
        return true;

    if (!should_join)
        return false;

    pthread_join(client->thread, NULL);
    pthread_mutex_lock(&client->mutex);
    client->thread_started = false;
    client->thread_exited = false;
    pthread_mutex_unlock(&client->mutex);
    return true;
}

void rdp_client_stop(RdpClient* client)
{
    bool should_join = false;

    if (!client)
        return;

    rdp_client_request_stop(client);

    pthread_mutex_lock(&client->mutex);
    should_join = client->thread_started;
    pthread_mutex_unlock(&client->mutex);

    if (should_join)
    {
        pthread_join(client->thread, NULL);
        pthread_mutex_lock(&client->mutex);
        client->thread_started = false;
        client->thread_exited = false;
        pthread_mutex_unlock(&client->mutex);
    }

    clear_client_config(client);
}

bool rdp_client_send_mouse(RdpClient* client, unsigned int flags, int x, int y)
{
#ifdef WITH_FREERDP
    RdpInputEvent event;
    UINT16 rdp_flags = 0;

    if (!client)
        return false;

    if (flags & RDP_MOUSE_MOVE)
        rdp_flags |= PTR_FLAGS_MOVE;
    if (flags & RDP_MOUSE_LEFT_DOWN)
        rdp_flags |= PTR_FLAGS_BUTTON1 | PTR_FLAGS_DOWN;
    if (flags & RDP_MOUSE_LEFT_UP)
        rdp_flags |= PTR_FLAGS_BUTTON1;
    if (flags & RDP_MOUSE_RIGHT_DOWN)
        rdp_flags |= PTR_FLAGS_BUTTON2 | PTR_FLAGS_DOWN;
    if (flags & RDP_MOUSE_RIGHT_UP)
        rdp_flags |= PTR_FLAGS_BUTTON2;

    memset(&event, 0, sizeof(event));
    event.type = RDP_INPUT_MOUSE;
    event.flags = rdp_flags;
    event.x = (UINT16)x;
    event.y = (UINT16)y;
    return queue_input_event(client, &event);
#else
    (void)client;
    (void)flags;
    (void)x;
    (void)y;
    return false;
#endif
}

bool rdp_client_send_wheel(RdpClient* client, bool horizontal, bool negative,
                           int rotation, int x, int y)
{
#ifdef WITH_FREERDP
    RdpInputEvent event;
    UINT16 rdp_flags;
    UINT16 wheel_rotation;

    if (!client)
        return false;

    if (rotation <= 0)
        rotation = 0x78;
    if (rotation > 0xFF)
        rotation = 0xFF;

    wheel_rotation = negative ?
                     (UINT16)((0x100 - rotation) & WheelRotationMask) :
                     (UINT16)(rotation & WheelRotationMask);

    rdp_flags = horizontal ? PTR_FLAGS_HWHEEL : PTR_FLAGS_WHEEL;
    if (negative)
        rdp_flags |= PTR_FLAGS_WHEEL_NEGATIVE;
    rdp_flags |= wheel_rotation;

    memset(&event, 0, sizeof(event));
    event.type = RDP_INPUT_MOUSE;
    event.flags = rdp_flags;
    event.x = (UINT16)x;
    event.y = (UINT16)y;
    {
        static unsigned int wheel_log_counter = 0;
        if ((wheel_log_counter++ % 32u) == 0u)
        {
            debug_log_printf("input_enqueue wheel horizontal=%s negative=%s rotation=%d flags=0x%04x x=%u y=%u",
                             horizontal ? "true" : "false",
                             negative ? "true" : "false", rotation,
                             event.flags, event.x, event.y);
        }
    }
    return queue_input_event(client, &event);
#else
    (void)client;
    (void)horizontal;
    (void)negative;
    (void)rotation;
    (void)x;
    (void)y;
    return false;
#endif
}

bool rdp_client_send_unicode(RdpClient* client, unsigned int codepoint)
{
#ifdef WITH_FREERDP
    RdpInputEvent event;

    if (!client || codepoint > 0xFFFFu)
        return false;

    memset(&event, 0, sizeof(event));
    event.type = RDP_INPUT_UNICODE;
    event.code = (UINT16)codepoint;
    debug_log_printf("input_enqueue unicode code=0x%04x", event.code);
    return queue_input_event(client, &event);
#else
    (void)client;
    (void)codepoint;
    return false;
#endif
}

bool rdp_client_send_scancode_event(RdpClient* client, unsigned int scancode,
                                    bool extended, bool pressed)
{
#ifdef WITH_FREERDP
    RdpInputEvent event;

    if (!client || scancode > 0xFFu)
        return false;

    memset(&event, 0, sizeof(event));
    event.type = RDP_INPUT_SCANCODE;
    event.code = (UINT16)scancode;
    event.extended = extended ? TRUE : FALSE;
    event.pressed = pressed ? TRUE : FALSE;
    debug_log_printf("input_enqueue scancode code=0x%02x extended=%s pressed=%s",
                     event.code, event.extended ? "true" : "false",
                     event.pressed ? "true" : "false");
    return queue_input_event(client, &event);
#else
    (void)client;
    (void)scancode;
    (void)extended;
    (void)pressed;
    return false;
#endif
}

bool rdp_client_send_scancode(RdpClient* client, unsigned int scancode, bool extended)
{
    bool down = rdp_client_send_scancode_event(client, scancode, extended, true);
    bool up = rdp_client_send_scancode_event(client, scancode, extended, false);
    return down && up;
}
