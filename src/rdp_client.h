#ifndef RDP_CLIENT_H
#define RDP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RDP_MOUSE_MOVE 0x0001u
#define RDP_MOUSE_LEFT_DOWN 0x0002u
#define RDP_MOUSE_LEFT_UP 0x0004u
#define RDP_MOUSE_RIGHT_DOWN 0x0008u
#define RDP_MOUSE_RIGHT_UP 0x0010u

#define RDP_KEY_SCANCODE_BACKSPACE 0x0Eu
#define RDP_KEY_SCANCODE_TAB 0x0Fu
#define RDP_KEY_SCANCODE_RETURN 0x1Cu
#define RDP_KEY_SCANCODE_ESCAPE 0x01u
#define RDP_KEY_SCANCODE_INSERT 0x52u
#define RDP_KEY_SCANCODE_DELETE 0x53u
#define RDP_KEY_SCANCODE_HOME 0x47u
#define RDP_KEY_SCANCODE_END 0x4Fu
#define RDP_KEY_SCANCODE_PAGE_UP 0x49u
#define RDP_KEY_SCANCODE_PAGE_DOWN 0x51u
#define RDP_KEY_SCANCODE_ARROW_LEFT 0x4Bu
#define RDP_KEY_SCANCODE_ARROW_RIGHT 0x4Du
#define RDP_KEY_SCANCODE_ARROW_UP 0x48u
#define RDP_KEY_SCANCODE_ARROW_DOWN 0x50u
#define RDP_KEY_SCANCODE_LEFT_SHIFT 0x2Au
#define RDP_KEY_SCANCODE_RIGHT_SHIFT 0x36u
#define RDP_KEY_SCANCODE_CTRL 0x1Du
#define RDP_KEY_SCANCODE_ALT 0x38u
#define RDP_KEY_SCANCODE_HANGUL 0x72u

typedef enum RdpClientState
{
    RDP_CLIENT_STATE_IDLE = 0,
    RDP_CLIENT_STATE_CONNECTING,
    RDP_CLIENT_STATE_CONNECTED,
    RDP_CLIENT_STATE_DISCONNECTED,
    RDP_CLIENT_STATE_FAILED
} RdpClientState;

typedef struct RdpClientConfig
{
    char host[128];
    int port;
    char username[128];
    char domain[128];
    char password[128];
    char alternate_shell[256];
    char shell_working_directory[256];
    bool remote_app;
    bool remote_app_disable_caps_check;
    char remote_app_program[256];
    char remote_app_name[256];
    char remote_app_cmdline[256];
    char remote_app_file[256];
    char remote_app_icon[256];
    char remote_app_guid[128];
    char remote_app_working_dir[256];
    unsigned int remote_app_expand_cmdline;
    unsigned int remote_app_expand_working_dir;
    int width;
    int height;
    int scale;
} RdpClientConfig;

typedef struct RdpClient RdpClient;

void rdp_client_config_clear(RdpClientConfig* config);

RdpClient* rdp_client_create(void);
void rdp_client_destroy(RdpClient* client);

bool rdp_client_start(RdpClient* client, const RdpClientConfig* config);
void rdp_client_request_stop(RdpClient* client);
bool rdp_client_try_join(RdpClient* client);
void rdp_client_stop(RdpClient* client);

RdpClientState rdp_client_get_state(RdpClient* client, char* status, size_t status_size);

bool rdp_client_lock_frame(RdpClient* client, const unsigned char** pixels, int* width,
                           int* height, int* stride, unsigned int* generation);
void rdp_client_unlock_frame(RdpClient* client);

bool rdp_client_send_mouse(RdpClient* client, unsigned int flags, int x, int y);
bool rdp_client_send_wheel(RdpClient* client, bool horizontal, bool negative,
                           int rotation, int x, int y);
bool rdp_client_send_unicode(RdpClient* client, unsigned int codepoint);
bool rdp_client_send_scancode_event(RdpClient* client, unsigned int scancode,
                                    bool extended, bool pressed);
bool rdp_client_send_scancode(RdpClient* client, unsigned int scancode, bool extended);

#ifdef __cplusplus
}
#endif

#endif
