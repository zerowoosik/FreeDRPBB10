/*
 * FreeDRPBB10 PoC
 *
 * Core Native + OpenGL ES 2.0 front-end for a minimal FreeRDP-backed
 * BlackBerry 10 RDP client.
 */

#include <screen/screen.h>
#include <bps/bps.h>
#include <bps/event.h>
#include <bps/navigator.h>
#include <bps/screen.h>
#include <bps/virtualkeyboard.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/keycodes.h>
#include <unistd.h>

#include "bbutil.h"
#include "rdp_client.h"

#define ARRAY_COUNT(x) (sizeof(x) / sizeof((x)[0]))
#define DEFAULT_RDP_WIDTH 720
#define DEFAULT_RDP_HEIGHT 720
#define DEFAULT_RDP_SCALE 100
#define RDP_MAX_DIMENSION 1920
#define RDP_MAX_PIXELS (1920 * 1080)
#define FRAME_POLL_TIMEOUT_MS 16
#define BACK_TOAST_SECONDS 3
#define UI_FONT_POINT_SIZE 15
#define UI_FONT_DPI 96
#define TOUCHPAD_MOVE_SCALE 1.25f
#define TOUCHPAD_TAP_MAX_MOVE 16.0f
#define TOUCHPAD_LONG_PRESS_MS 600u
#define TOUCHPAD_REMOTE_MOVE_INTERVAL_MS 16u
#define TOUCHPAD_SCROLL_STEP_PIXELS 64.0f
#define TOUCHPAD_WHEEL_ROTATION 0x78
#define PHYSICAL_TRACKPAD_MOVE_SCALE 1.25f
#define PHYSICAL_TRACKPAD_DIGITAL_STEP 8.0f
#define PHYSICAL_TRACKPAD_CLICK_MAX_MOVE 10.0f
#define PHYSICAL_TRACKPAD_LONG_PRESS_MS 600u
#define FORM_TRACKPAD_NAV_THRESHOLD 64.0f
#define FORM_TRACKPAD_NAV_STEP_MS 70u
#define FORM_TRACKPAD_NAV_QUEUE_MAX 5
#define FORM_TRACKPAD_HORIZONTAL_REJECT_RATIO 2.5f
#define FORM_MARGIN_X 24.0f
#define FORM_FIELD_HEIGHT 50.0f
#define FORM_FIELD_GAP 10.0f
#define FORM_LABEL_WIDTH 132.0f
#define FORM_TOP_OFFSET 168.0f
#define FORM_VISIBLE_TOP_MARGIN 110.0f
#define FORM_VISIBLE_BOTTOM 20.0f
#define FORM_CONNECT_TOP_GAP 26.0f
#define FORM_CONNECT_HEIGHT 52.0f
#define FORM_REMEMBER_GAP 52.0f
#define FORM_REMEMBER_HEIGHT 34.0f
#define FORM_TOUCH_SCROLL_THRESHOLD 4.0f
#define FORM_TOUCH_SCROLL_SCALE 0.55f
#define LOADING_SPINNER_SEGMENTS 12
#define LOADING_SPINNER_STEP_MS 80u
#define MODIFIER_INDICATOR_SIZE 36.0f
#define MODIFIER_INDICATOR_GAP 6.0f
#define MODIFIER_INDICATOR_MARGIN 10.0f
#define PI_F 3.14159265358979323846f
#define MAX_TOUCH_POINTS 8
#define TOUCH_ID_INVALID (-1)
#define MAX_BPS_EVENTS_PER_FRAME 64
#define FORM_MAX_BPS_EVENTS_PER_FRAME 8
#define MAX_RELATIVE_MOVES_PER_FRAME 4
#define MAX_RDP_FILES 8
#define MAX_RDP_FILE_OPTIONS (MAX_RDP_FILES + 1)
#define RDP_FILE_NAME_SIZE 128
#define RDP_FILE_PATH_SIZE 320
#define RDP_FILE_MAX_BYTES 65536u
#define BB10_KEYCODE_SYM (KEYCODE_PC_KEYS + 0xd3)
#define APP_SHARED_DIR "/accounts/1000/shared/misc/Free"
#define APP_PROFILE_FILE APP_SHARED_DIR "/FreeDRPBB10-profile.txt"

typedef struct Rect
{
    float x;
    float y;
    float w;
    float h;
} Rect;

typedef enum AppMode
{
    APP_MODE_FORM = 0,
    APP_MODE_CONNECTING,
    APP_MODE_RDP,
    APP_MODE_ERROR
} AppMode;

typedef enum FieldId
{
    FIELD_HOST = 0,
    FIELD_PORT,
    FIELD_USERNAME,
    FIELD_DOMAIN,
    FIELD_PASSWORD,
    FIELD_WIDTH,
    FIELD_HEIGHT,
    FIELD_SCALE,
    FIELD_RDP_FILE,
    FIELD_COUNT
} FieldId;

typedef enum FormFocusTarget
{
    FORM_FOCUS_FIELD_HOST = FIELD_HOST,
    FORM_FOCUS_FIELD_PORT = FIELD_PORT,
    FORM_FOCUS_FIELD_USERNAME = FIELD_USERNAME,
    FORM_FOCUS_FIELD_DOMAIN = FIELD_DOMAIN,
    FORM_FOCUS_FIELD_PASSWORD = FIELD_PASSWORD,
    FORM_FOCUS_FIELD_WIDTH = FIELD_WIDTH,
    FORM_FOCUS_FIELD_HEIGHT = FIELD_HEIGHT,
    FORM_FOCUS_FIELD_SCALE = FIELD_SCALE,
    FORM_FOCUS_FIELD_RDP_FILE = FIELD_RDP_FILE,
    FORM_FOCUS_CONNECT,
    FORM_FOCUS_REMEMBER,
    FORM_FOCUS_COUNT
} FormFocusTarget;

typedef struct InputField
{
    const char* label;
    char value[128];
    bool secret;
    bool numeric;
} InputField;

typedef struct RdpFileLoadResult
{
    bool loaded_any;
    bool alternate_shell;
    bool remote_app;
    bool remote_app_program;
} RdpFileLoadResult;

typedef enum RdpTouchMode
{
    RDP_TOUCH_MODE_NONE = 0,
    RDP_TOUCH_MODE_POINTER,
    RDP_TOUCH_MODE_SCROLL,
    RDP_TOUCH_MODE_DRAG
} RdpTouchMode;

typedef struct TouchPoint
{
    bool active;
    bool sym_drag_candidate;
    int id;
    float x;
    float y;
    float last_x;
    float last_y;
    float down_x;
    float down_y;
    uint64_t down_ms;
} TouchPoint;

typedef struct PendingTouchMove
{
    bool active;
    int touch_id;
    float x;
    float y;
    unsigned int count;
} PendingTouchMove;

typedef struct PendingRelativeMove
{
    bool active;
    int screen_type;
    float dx;
    float dy;
    unsigned int count;
} PendingRelativeMove;

static screen_context_t g_screen_context;
static int g_exit_application = 0;

static EGLint g_surface_width = 0;
static EGLint g_surface_height = 0;

static font_t* g_font = NULL;
static GLuint g_rect_program = 0;
static GLint g_rect_position_loc = -1;
static GLint g_rect_color_loc = -1;

static GLuint g_texture_program = 0;
static GLint g_texture_position_loc = -1;
static GLint g_texture_coord_loc = -1;
static GLint g_texture_sampler_loc = -1;
static GLuint g_rdp_texture = 0;
static unsigned int g_uploaded_generation = 0;
static unsigned char* g_frame_upload_buffer = NULL;
static size_t g_frame_upload_buffer_size = 0;
static int g_texture_width = 0;
static int g_texture_height = 0;
static GLint g_max_texture_size = RDP_MAX_DIMENSION;

static RdpClient* g_rdp = NULL;
static RdpClient* g_stopping_rdp = NULL;
static AppMode g_mode = APP_MODE_FORM;
static FieldId g_active_field = FIELD_HOST;
static FormFocusTarget g_form_focus = FORM_FOCUS_FIELD_HOST;
static bool g_form_editing = true;
static float g_form_trackpad_y_accum = 0.0f;
static uint64_t g_form_trackpad_next_nav_ms = 0;
static int g_form_trackpad_pending_steps = 0;
static float g_form_scroll_y = 0.0f;
static bool g_form_touch_active = false;
static bool g_form_touch_scrolled = false;
static int g_form_touch_id = TOUCH_ID_INVALID;
static float g_form_touch_down_x = 0.0f;
static float g_form_touch_down_y = 0.0f;
static float g_form_touch_last_y = 0.0f;
static bool g_form_trackpad_render_requested = false;
static char g_status_text[256] = "Enter connection details";

static InputField g_fields[FIELD_COUNT] = {
    { "Server", "", false, false },
    { "Port", "3389", false, true },
    { "User", "", false, false },
    { "Domain", "", false, false },
    { "Password", "", true, false },
    { "Width", "720", false, true },
    { "Height", "720", false, true },
    { "Scale", "100%", false, false },
    { "RDP File", "Manual", false, false },
};

static const int g_scale_options[] = { 100, 125, 150, 175, 200, 225, 250, 275, 300 };
static size_t g_scale_index = 0;
static size_t g_scale_focus_index = 0;
static char g_rdp_file_names[MAX_RDP_FILES][RDP_FILE_NAME_SIZE];
static size_t g_rdp_file_count = 0;
static size_t g_rdp_file_index = 0;
static size_t g_rdp_file_focus_index = 0;
static char g_saved_rdp_file_name[RDP_FILE_NAME_SIZE];
static char g_loaded_rdp_file_name[RDP_FILE_NAME_SIZE];
static char g_alternate_shell[256];
static char g_shell_working_directory[256];
static bool g_remote_app_mode = false;
static bool g_remote_app_disable_caps_check = false;
static char g_remote_app_program[256];
static char g_remote_app_name[256];
static char g_remote_app_cmdline[256];
static char g_remote_app_file[256];
static char g_remote_app_icon[256];
static char g_remote_app_guid[128];
static char g_remote_app_working_dir[256];
static unsigned int g_remote_app_expand_cmdline = 0;
static unsigned int g_remote_app_expand_working_dir = 0;

static Rect g_field_rects[FIELD_COUNT];
static Rect g_scale_option_rects[ARRAY_COUNT(g_scale_options)];
static Rect g_rdp_file_option_rects[MAX_RDP_FILE_OPTIONS];
static Rect g_connect_rect;
static Rect g_back_rect;
static Rect g_remember_rect;
static Rect g_rdp_viewport;
static int g_rdp_frame_width = 0;
static int g_rdp_frame_height = 0;
static TouchPoint g_touch_points[MAX_TOUCH_POINTS];
static RdpTouchMode g_touch_mode = RDP_TOUCH_MODE_NONE;
static int g_primary_touch_id = TOUCH_ID_INVALID;
static bool g_touch_suppress_until_release = false;
static bool g_pointer_gesture_moved = false;
static bool g_long_press_sent = false;
static bool g_left_drag_active = false;
static bool g_touch_sym_drag_active = false;
static uint64_t g_pointer_down_ms = 0;
static float g_scroll_last_x = 0.0f;
static float g_scroll_last_y = 0.0f;
static float g_scroll_accum_x = 0.0f;
static float g_scroll_accum_y = 0.0f;
static bool g_pending_remote_pointer_move = false;
static uint64_t g_last_remote_pointer_move_ms = 0;
static bool g_screen_pointer_button_down = false;
static bool g_screen_pointer_moved_while_down = false;
static bool g_screen_pointer_right_click_sent = false;
static bool g_screen_pointer_have_position = false;
static int g_screen_pointer_last_x = 0;
static int g_screen_pointer_last_y = 0;
static int g_screen_pointer_last_buttons = 0;
static uint64_t g_screen_pointer_down_ms = 0;
static float g_screen_pointer_press_dx = 0.0f;
static float g_screen_pointer_press_dy = 0.0f;
static bool g_screen_pointer_sym_drag_active = false;
static bool g_rdp_pointer_initialized = false;
static float g_rdp_pointer_xf = 0.0f;
static float g_rdp_pointer_yf = 0.0f;
static int g_rdp_pointer_x = 0;
static int g_rdp_pointer_y = 0;
static bool g_scale_dropdown_open = false;
static bool g_rdp_file_dropdown_open = false;
static bool g_local_left_alt_down = false;
static bool g_local_right_alt_down = false;
static bool g_local_left_shift_down = false;
static bool g_local_right_shift_down = false;
static bool g_local_sym_down = false;
static bool g_local_alt_consumed = false;
static bool g_local_shift_consumed = false;
static bool g_local_sym_consumed = false;
static bool g_pending_alt_once = false;
static bool g_pending_shift_once = false;
static bool g_pending_sym_once = false;
static char g_modifier_indicator_last = '\0';
static bool g_ignore_os_alt_modifier = false;
static bool g_remember_profile = false;
static int g_alt_symbol_cache[128];
static bool g_remote_hangul_mode = false;
static bool g_remote_left_alt_down = false;
static bool g_remote_right_alt_down = false;
static bool g_remote_alt_tab_hold = false;
static bool g_remote_left_shift_down = false;
static bool g_remote_right_shift_down = false;
static time_t g_back_toast_until = 0;

static void poll_stopping_rdp(void);
static bool cleanup_finished_rdp_session(RdpClientState state, const char* status);
static void show_keyboard_for_field(FieldId field);
static bool begin_left_drag(void);
static void finish_left_drag(void);
static void finish_touch_sym_drag(const char* reason);
static void finish_screen_pointer_sym_drag(const char* reason);

#ifdef VARIANT_g
#define APP_DEBUG_LOG_DIR APP_SHARED_DIR
#define APP_DEBUG_LOG_FILE APP_DEBUG_LOG_DIR "/FreeDRPBB10-debug.log"
#define APP_SANDBOX_LOG_DIR "logs"
#define APP_SANDBOX_DEBUG_LOG_FILE APP_SANDBOX_LOG_DIR "/FreeDRPBB10-debug.log"
#define APP_SANDBOX_WLOG_FILE APP_SANDBOX_LOG_DIR "/FreeDRPBB10-freerdp-wlog.log"

static bool g_main_debug_logs_truncated = false;

static void main_debug_prepare_dir(const char* path)
{
    if (!path)
        return;

    errno = 0;
    if (mkdir(path, 0777) == 0 || errno == EEXIST)
        chmod(path, 0777);
}

static void main_debug_truncate_file(const char* path)
{
    FILE* fp;

    if (!path)
        return;

    fp = fopen(path, "w");
    if (!fp)
        return;

    fclose(fp);
}

static void main_debug_write_line(const char* path, const char* timestamp,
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

static void main_debug_log_printf(const char* fmt, ...)
{
    time_t now;
    struct tm* tm_info;
    char timestamp[32];
    char message[2048];
    va_list ap;

    main_debug_prepare_dir(APP_DEBUG_LOG_DIR);
    main_debug_prepare_dir(APP_SANDBOX_LOG_DIR);
    if (!g_main_debug_logs_truncated)
    {
        main_debug_truncate_file(APP_DEBUG_LOG_FILE);
        main_debug_truncate_file(APP_SANDBOX_DEBUG_LOG_FILE);
        main_debug_truncate_file(APP_SANDBOX_WLOG_FILE);
        g_main_debug_logs_truncated = true;
    }

    now = time(NULL);
    tm_info = localtime(&now);
    if (tm_info)
        strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
    else
        snprintf(timestamp, sizeof(timestamp), "unknown-time");

    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    main_debug_write_line(APP_DEBUG_LOG_FILE, timestamp, message);
    main_debug_write_line(APP_SANDBOX_DEBUG_LOG_FILE, timestamp, message);
}
#else
#define main_debug_log_printf(...) ((void)0)
#endif

static void set_status(const char* text)
{
    if (!text)
        text = "";

    snprintf(g_status_text, sizeof(g_status_text), "%s", text);
}

static time_t now_seconds(void)
{
    return time(NULL);
}

static uint64_t monotonic_milliseconds(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
    {
        return ((uint64_t)ts.tv_sec * 1000u) +
               ((uint64_t)ts.tv_nsec / 1000000u);
    }

    return (uint64_t)time(NULL) * 1000u;
}

static float distance_squared(float ax, float ay, float bx, float by)
{
    const float dx = ax - bx;
    const float dy = ay - by;

    return (dx * dx) + (dy * dy);
}

static bool back_toast_active(void)
{
    return g_back_toast_until > now_seconds();
}

static int back_toast_remaining_seconds(void)
{
    const time_t now = now_seconds();
    long remaining;

    if (g_back_toast_until <= now)
        return 0;

    remaining = (long)(g_back_toast_until - now);
    if (remaining < 1)
        remaining = 1;
    if (remaining > BACK_TOAST_SECONDS)
        remaining = BACK_TOAST_SECONDS;

    return (int)remaining;
}

static void show_back_toast(void)
{
    g_back_toast_until = now_seconds() + BACK_TOAST_SECONDS;
}

static void clear_back_toast(void)
{
    g_back_toast_until = 0;
}

static void clear_password_field(void)
{
    volatile char* bytes = g_fields[FIELD_PASSWORD].value;
    size_t size = sizeof(g_fields[FIELD_PASSWORD].value);

    while (size--)
        *bytes++ = '\0';
}

static bool point_in_rect(float x, float y, Rect rect)
{
    return (x >= rect.x) && (x <= rect.x + rect.w) && (y >= rect.y) && (y <= rect.y + rect.h);
}

static float clampf(float v, float min_v, float max_v)
{
    if (v < min_v)
        return min_v;
    if (v > max_v)
        return max_v;
    return v;
}

static int clampi(int v, int min_v, int max_v)
{
    if (v < min_v)
        return min_v;
    if (v > max_v)
        return max_v;
    return v;
}

static void set_scale_field_value(size_t index)
{
    if (index >= ARRAY_COUNT(g_scale_options))
        index = 0;

    g_scale_index = index;
    g_scale_focus_index = index;
    snprintf(g_fields[FIELD_SCALE].value, sizeof(g_fields[FIELD_SCALE].value), "%d%%",
             g_scale_options[g_scale_index]);
}

static void cycle_scale_field(void)
{
    set_scale_field_value((g_scale_index + 1u) % ARRAY_COUNT(g_scale_options));
}

static bool form_focus_is_field(FormFocusTarget focus)
{
    return focus >= FORM_FOCUS_FIELD_HOST && focus <= FORM_FOCUS_FIELD_RDP_FILE;
}

static FieldId form_focus_field(FormFocusTarget focus)
{
    if (!form_focus_is_field(focus))
        return FIELD_HOST;

    return (FieldId)focus;
}

static FormFocusTarget form_focus_from_field(FieldId field)
{
    if (field < FIELD_HOST || field >= FIELD_COUNT)
        return FORM_FOCUS_FIELD_HOST;

    return (FormFocusTarget)field;
}

static bool form_focus_matches_field(FieldId field)
{
    return form_focus_is_field(g_form_focus) && form_focus_field(g_form_focus) == field;
}

static bool ensure_shared_dir(void)
{
    int rc;

    errno = 0;
    rc = mkdir(APP_SHARED_DIR, 0777);
    if (rc == 0 || errno == EEXIST)
    {
        chmod(APP_SHARED_DIR, 0777);
        return true;
    }

    return false;
}

static void set_field_text(FieldId field, const char* value)
{
    if (field < 0 || field >= FIELD_COUNT || !value)
        return;

    snprintf(g_fields[field].value, sizeof(g_fields[field].value), "%s", value);
}

static void trim_line_end(char* text)
{
    size_t len;

    if (!text)
        return;

    len = strlen(text);
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
        text[--len] = '\0';
}

static void set_scale_from_saved_value(const char* value)
{
    char* end = NULL;
    long scale;
    size_t i;

    if (!value || value[0] == '\0')
        return;

    errno = 0;
    scale = strtol(value, &end, 10);
    if (end == value || errno == ERANGE)
        return;

    for (i = 0; i < ARRAY_COUNT(g_scale_options); i++)
    {
        if (g_scale_options[i] == scale)
        {
            set_scale_field_value(i);
            return;
        }
    }
}

static bool ascii_equal_ignore_case(const char* a, const char* b)
{
    if (!a || !b)
        return false;

    while (*a && *b)
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }

    return *a == '\0' && *b == '\0';
}

static bool ascii_ends_with_ignore_case(const char* text, const char* suffix)
{
    size_t text_len;
    size_t suffix_len;

    if (!text || !suffix)
        return false;

    text_len = strlen(text);
    suffix_len = strlen(suffix);
    if (text_len < suffix_len)
        return false;

    return ascii_equal_ignore_case(text + text_len - suffix_len, suffix);
}

static char* trim_ascii_whitespace(char* text)
{
    char* end;

    if (!text)
        return text;

    while (*text && isspace((unsigned char)*text))
        text++;

    end = text + strlen(text);
    while (end > text && isspace((unsigned char)*(end - 1)))
        *(--end) = '\0';

    return text;
}

static void format_compact_text(const char* text, char* out, size_t out_size,
                                size_t max_chars)
{
    size_t len;
    size_t copy_len;

    if (!out || out_size == 0)
        return;

    out[0] = '\0';
    if (!text)
        return;

    len = strlen(text);
    if (len <= max_chars || max_chars < 4 || out_size <= 4)
    {
        snprintf(out, out_size, "%s", text);
        return;
    }

    copy_len = max_chars - 3;
    if (copy_len >= out_size)
        copy_len = out_size - 4;

    memcpy(out, text, copy_len);
    snprintf(out + copy_len, out_size - copy_len, "...");
}

static void update_rdp_file_field_value(void)
{
    if (g_rdp_file_index == 0 || g_rdp_file_index > g_rdp_file_count)
    {
        if (g_saved_rdp_file_name[0])
            format_compact_text(g_saved_rdp_file_name, g_fields[FIELD_RDP_FILE].value,
                                sizeof(g_fields[FIELD_RDP_FILE].value), 38u);
        else
            snprintf(g_fields[FIELD_RDP_FILE].value,
                     sizeof(g_fields[FIELD_RDP_FILE].value), "Manual");
        return;
    }

    format_compact_text(g_rdp_file_names[g_rdp_file_index - 1],
                        g_fields[FIELD_RDP_FILE].value,
                        sizeof(g_fields[FIELD_RDP_FILE].value), 38u);
}

static size_t rdp_file_option_count(void)
{
    return g_rdp_file_count + 1u;
}

static const char* rdp_file_option_name(size_t index)
{
    if (index == 0)
        return "Manual";
    if (index <= g_rdp_file_count)
        return g_rdp_file_names[index - 1u];
    return "";
}

static void clear_alternate_shell_config(void)
{
    memset(g_alternate_shell, 0, sizeof(g_alternate_shell));
    memset(g_shell_working_directory, 0, sizeof(g_shell_working_directory));
    g_remote_app_mode = false;
    g_remote_app_disable_caps_check = false;
    memset(g_remote_app_program, 0, sizeof(g_remote_app_program));
    memset(g_remote_app_name, 0, sizeof(g_remote_app_name));
    memset(g_remote_app_cmdline, 0, sizeof(g_remote_app_cmdline));
    memset(g_remote_app_file, 0, sizeof(g_remote_app_file));
    memset(g_remote_app_icon, 0, sizeof(g_remote_app_icon));
    memset(g_remote_app_guid, 0, sizeof(g_remote_app_guid));
    memset(g_remote_app_working_dir, 0, sizeof(g_remote_app_working_dir));
    g_remote_app_expand_cmdline = 0;
    g_remote_app_expand_working_dir = 0;
}

static void refresh_rdp_file_list(void)
{
    DIR* dir;
    struct dirent* entry;
    char selected[RDP_FILE_NAME_SIZE] = "";
    size_t i;

    if (g_rdp_file_index > 0 && g_rdp_file_index <= g_rdp_file_count)
        snprintf(selected, sizeof(selected), "%s", g_rdp_file_names[g_rdp_file_index - 1u]);
    else if (g_saved_rdp_file_name[0])
        snprintf(selected, sizeof(selected), "%s", g_saved_rdp_file_name);

    g_rdp_file_count = 0;
    memset(g_rdp_file_names, 0, sizeof(g_rdp_file_names));

    dir = opendir(APP_SHARED_DIR);
    if (!dir)
    {
        g_rdp_file_index = 0;
        g_rdp_file_focus_index = 0;
        update_rdp_file_field_value();
        main_debug_log_printf("rdp_file_list_open_failed path=%s errno=%d",
                              APP_SHARED_DIR, errno);
        return;
    }

    while ((entry = readdir(dir)) != NULL && g_rdp_file_count < MAX_RDP_FILES)
    {
        if (entry->d_name[0] == '.')
            continue;
        if (!ascii_ends_with_ignore_case(entry->d_name, ".rdp"))
            continue;

        snprintf(g_rdp_file_names[g_rdp_file_count],
                 sizeof(g_rdp_file_names[g_rdp_file_count]), "%s", entry->d_name);
        g_rdp_file_count++;
    }

    closedir(dir);

    g_rdp_file_index = 0;
    if (selected[0])
    {
        for (i = 0; i < g_rdp_file_count; i++)
        {
            if (strcmp(selected, g_rdp_file_names[i]) == 0)
            {
                g_rdp_file_index = i + 1u;
                break;
            }
        }
    }

    if (g_rdp_file_focus_index >= rdp_file_option_count())
        g_rdp_file_focus_index = 0;
    update_rdp_file_field_value();
    main_debug_log_printf("rdp_file_list count=%u selected=%u",
                          (unsigned int)g_rdp_file_count,
                          (unsigned int)g_rdp_file_index);
}

static bool parse_int_text(const char* text, int* out)
{
    char* end = NULL;
    long value;

    if (!text || !out)
        return false;

    errno = 0;
    value = strtol(text, &end, 10);
    if (end == text || errno == ERANGE)
        return false;

    *out = (int)value;
    return true;
}

static void set_scale_from_int(int scale)
{
    size_t i;
    size_t best = 0;
    int best_delta = INT_MAX;

    for (i = 0; i < ARRAY_COUNT(g_scale_options); i++)
    {
        int delta = abs(g_scale_options[i] - scale);
        if (delta < best_delta)
        {
            best = i;
            best_delta = delta;
        }
    }

    set_scale_field_value(best);
}

static void set_host_from_rdp_value(const char* value)
{
    char host[sizeof(g_fields[FIELD_HOST].value)];
    char* colon;
    char* p;

    if (!value || !*value)
        return;

    snprintf(host, sizeof(host), "%s", value);
    colon = strrchr(host, ':');
    if (colon && strchr(host, ':') == colon && colon[1] != '\0')
    {
        bool port_digits = true;
        for (p = colon + 1; *p; p++)
        {
            if (!isdigit((unsigned char)*p))
            {
                port_digits = false;
                break;
            }
        }

        if (port_digits)
        {
            *colon = '\0';
            set_field_text(FIELD_PORT, colon + 1);
        }
    }

    set_field_text(FIELD_HOST, host);
}

static void set_username_from_rdp_value(const char* value)
{
    const char* slash;

    if (!value || !*value)
        return;

    slash = strchr(value, '\\');
    if (slash && slash > value && slash[1] != '\0')
    {
        char domain[sizeof(g_fields[FIELD_DOMAIN].value)];
        size_t domain_len = (size_t)(slash - value);

        if (domain_len >= sizeof(domain))
            domain_len = sizeof(domain) - 1u;
        memcpy(domain, value, domain_len);
        domain[domain_len] = '\0';
        set_field_text(FIELD_DOMAIN, domain);
        set_field_text(FIELD_USERNAME, slash + 1);
    }
    else
    {
        set_field_text(FIELD_USERNAME, value);
    }
}

static char* read_rdp_file_text(const char* path)
{
    FILE* fp;
    long size_long;
    size_t size;
    unsigned char* bytes;
    char* text;
    size_t read_size;
    size_t i;
    size_t j = 0;
    bool utf16le = false;
    size_t start = 0;

    fp = fopen(path, "rb");
    if (!fp)
        return NULL;

    if (fseek(fp, 0, SEEK_END) != 0)
    {
        fclose(fp);
        return NULL;
    }

    size_long = ftell(fp);
    if (size_long <= 0 || (unsigned long)size_long > RDP_FILE_MAX_BYTES)
    {
        fclose(fp);
        return NULL;
    }

    size = (size_t)size_long;
    if (fseek(fp, 0, SEEK_SET) != 0)
    {
        fclose(fp);
        return NULL;
    }

    bytes = (unsigned char*)malloc(size);
    if (!bytes)
    {
        fclose(fp);
        return NULL;
    }

    read_size = fread(bytes, 1, size, fp);
    fclose(fp);
    if (read_size != size)
    {
        free(bytes);
        return NULL;
    }

    if (size >= 2u && bytes[0] == 0xffu && bytes[1] == 0xfeu)
    {
        utf16le = true;
        start = 2u;
    }
    else if (size >= 4u && bytes[1] == 0 && bytes[3] == 0)
    {
        utf16le = true;
    }
    else if (size >= 3u && bytes[0] == 0xefu && bytes[1] == 0xbbu && bytes[2] == 0xbfu)
    {
        start = 3u;
    }

    text = (char*)malloc(size + 1u);
    if (!text)
    {
        free(bytes);
        return NULL;
    }

    if (utf16le)
    {
        for (i = start; i + 1u < size; i += 2u)
        {
            if (bytes[i + 1u] == 0)
                text[j++] = (char)bytes[i];
            else
                text[j++] = '?';
        }
    }
    else
    {
        for (i = start; i < size; i++)
            text[j++] = (char)bytes[i];
    }

    text[j] = '\0';
    free(bytes);
    return text;
}

static void apply_rdp_setting(const char* key, const char* value,
                              RdpFileLoadResult* result)
{
    int int_value;

    if (!key || !value || !result)
        return;

    if (ascii_equal_ignore_case(key, "full address"))
    {
        set_host_from_rdp_value(value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "server port") && parse_int_text(value, &int_value))
    {
        snprintf(g_fields[FIELD_PORT].value, sizeof(g_fields[FIELD_PORT].value), "%d",
                 clampi(int_value, 1, 65535));
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "username"))
    {
        set_username_from_rdp_value(value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "domain"))
    {
        set_field_text(FIELD_DOMAIN, value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "desktopwidth") && parse_int_text(value, &int_value))
    {
        snprintf(g_fields[FIELD_WIDTH].value, sizeof(g_fields[FIELD_WIDTH].value), "%d",
                 clampi(int_value, 320, 4096));
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "desktopheight") && parse_int_text(value, &int_value))
    {
        snprintf(g_fields[FIELD_HEIGHT].value, sizeof(g_fields[FIELD_HEIGHT].value), "%d",
                 clampi(int_value, 240, 4096));
        result->loaded_any = true;
    }
    else if ((ascii_equal_ignore_case(key, "desktopscalefactor") ||
              ascii_equal_ignore_case(key, "desktop scale factor")) &&
             parse_int_text(value, &int_value))
    {
        set_scale_from_int(clampi(int_value, 100, 300));
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "alternate shell"))
    {
        snprintf(g_alternate_shell, sizeof(g_alternate_shell), "%s", value);
        result->alternate_shell = g_alternate_shell[0] != '\0';
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "shell working directory"))
    {
        snprintf(g_shell_working_directory, sizeof(g_shell_working_directory), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationmode") &&
             parse_int_text(value, &int_value) && int_value != 0)
    {
        g_remote_app_mode = true;
        result->remote_app = true;
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationprogram"))
    {
        snprintf(g_remote_app_program, sizeof(g_remote_app_program), "%s", value);
        result->remote_app = g_remote_app_program[0] != '\0';
        result->remote_app_program = g_remote_app_program[0] != '\0';
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationname"))
    {
        snprintf(g_remote_app_name, sizeof(g_remote_app_name), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationcmdline"))
    {
        snprintf(g_remote_app_cmdline, sizeof(g_remote_app_cmdline), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationfile"))
    {
        snprintf(g_remote_app_file, sizeof(g_remote_app_file), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationicon"))
    {
        snprintf(g_remote_app_icon, sizeof(g_remote_app_icon), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationguid"))
    {
        snprintf(g_remote_app_guid, sizeof(g_remote_app_guid), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationworkingdir"))
    {
        snprintf(g_remote_app_working_dir, sizeof(g_remote_app_working_dir), "%s", value);
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationexpandcmdline") &&
             parse_int_text(value, &int_value))
    {
        g_remote_app_expand_cmdline = int_value != 0 ? 1u : 0u;
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "remoteapplicationexpandworkingdir") &&
             parse_int_text(value, &int_value))
    {
        g_remote_app_expand_working_dir = int_value != 0 ? 1u : 0u;
        result->loaded_any = true;
    }
    else if (ascii_equal_ignore_case(key, "disableremoteappcapscheck") &&
             parse_int_text(value, &int_value))
    {
        g_remote_app_disable_caps_check = int_value != 0;
        result->loaded_any = true;
    }
}

static RdpFileLoadResult parse_rdp_file_text(char* text)
{
    RdpFileLoadResult result = { false, false, false, false };
    char* line = text;

    while (line && *line)
    {
        char* next = line;
        char* colon1;
        char* colon2;
        char* key;
        char* value;

        while (*next && *next != '\n' && *next != '\r')
            next++;
        if (*next)
        {
            *next++ = '\0';
            while (*next == '\n' || *next == '\r')
                next++;
        }

        key = trim_ascii_whitespace(line);
        colon1 = strchr(key, ':');
        if (colon1)
        {
            *colon1++ = '\0';
            colon2 = strchr(colon1, ':');
            if (colon2)
            {
                *colon2++ = '\0';
                value = trim_ascii_whitespace(colon2);
                apply_rdp_setting(trim_ascii_whitespace(key), value, &result);
            }
        }

        line = next;
    }

    return result;
}

static bool load_rdp_file_by_index(size_t index)
{
    char path[RDP_FILE_PATH_SIZE];
    char* text;
    RdpFileLoadResult result;

    if (index == 0)
    {
        g_rdp_file_index = 0;
        g_rdp_file_focus_index = 0;
        clear_alternate_shell_config();
        g_saved_rdp_file_name[0] = '\0';
        g_loaded_rdp_file_name[0] = '\0';
        update_rdp_file_field_value();
        set_status("Manual connection details");
        main_debug_log_printf("rdp_file_manual");
        return true;
    }

    if (index > g_rdp_file_count)
        return false;

    snprintf(path, sizeof(path), "%s/%s", APP_SHARED_DIR, g_rdp_file_names[index - 1u]);
    text = read_rdp_file_text(path);
    if (!text)
    {
        set_status("Could not read RDP file");
        main_debug_log_printf("rdp_file_read_failed path=%s", path);
        return false;
    }

    clear_alternate_shell_config();
    result = parse_rdp_file_text(text);
    free(text);

    if (!result.loaded_any)
    {
        set_status("RDP file has no usable settings");
        main_debug_log_printf("rdp_file_parse_empty path=%s", path);
        return false;
    }

    g_rdp_file_index = index;
    g_rdp_file_focus_index = index;
    snprintf(g_saved_rdp_file_name, sizeof(g_saved_rdp_file_name), "%s",
             g_rdp_file_names[index - 1u]);
    snprintf(g_loaded_rdp_file_name, sizeof(g_loaded_rdp_file_name), "%s",
             g_saved_rdp_file_name);
    update_rdp_file_field_value();

    if (result.remote_app && result.remote_app_program)
        set_status("RDP file loaded; RemoteApp mode");
    else if (result.remote_app)
        set_status("RDP file loaded; RemoteApp missing program");
    else if (result.alternate_shell)
        set_status("RDP file loaded; Program mode");
    else
        set_status("RDP file loaded");

    main_debug_log_printf("rdp_file_loaded path=%s alt_shell=%s remote_app=%s "
                          "remote_program=\"%s\" remote_name=\"%s\" remote_cmdline=\"%s\"",
                          path,
                          result.alternate_shell ? "true" : "false",
                          result.remote_app ? "true" : "false",
                          g_remote_app_program,
                          g_remote_app_name,
                          g_remote_app_cmdline);
    return true;
}

static bool ensure_selected_rdp_file_loaded(void)
{
    const char* selected_name;

    if (g_rdp_file_index == 0 || g_rdp_file_index > g_rdp_file_count)
        return true;

    selected_name = g_rdp_file_names[g_rdp_file_index - 1u];
    if (selected_name[0] && strcmp(selected_name, g_loaded_rdp_file_name) == 0)
        return true;

    main_debug_log_printf("rdp_file_autoload selected=%u name=\"%s\" loaded=\"%s\"",
                          (unsigned int)g_rdp_file_index,
                          selected_name ? selected_name : "",
                          g_loaded_rdp_file_name);
    return load_rdp_file_by_index(g_rdp_file_index);
}

static bool save_connection_profile(void)
{
    FILE* fp;

    if (!ensure_shared_dir())
        return false;

    fp = fopen(APP_PROFILE_FILE, "w");
    if (!fp)
        return false;

    fprintf(fp, "version=1\n");
    fprintf(fp, "host=%s\n", g_fields[FIELD_HOST].value);
    fprintf(fp, "port=%s\n", g_fields[FIELD_PORT].value);
    fprintf(fp, "username=%s\n", g_fields[FIELD_USERNAME].value);
    fprintf(fp, "domain=%s\n", g_fields[FIELD_DOMAIN].value);
    fprintf(fp, "password=%s\n", g_fields[FIELD_PASSWORD].value);
    fprintf(fp, "width=%s\n", g_fields[FIELD_WIDTH].value);
    fprintf(fp, "height=%s\n", g_fields[FIELD_HEIGHT].value);
    fprintf(fp, "scale=%d\n", g_scale_options[g_scale_index]);
    fprintf(fp, "rdp_file=%s\n",
            (g_rdp_file_index > 0 && g_rdp_file_index <= g_rdp_file_count) ?
                g_rdp_file_names[g_rdp_file_index - 1u] : g_saved_rdp_file_name);
    fprintf(fp, "alternate_shell=%s\n", g_alternate_shell);
    fprintf(fp, "shell_working_directory=%s\n", g_shell_working_directory);
    fprintf(fp, "remote_app=%d\n", g_remote_app_mode ? 1 : 0);
    fprintf(fp, "remote_app_disable_caps_check=%d\n",
            g_remote_app_disable_caps_check ? 1 : 0);
    fprintf(fp, "remote_app_program=%s\n", g_remote_app_program);
    fprintf(fp, "remote_app_name=%s\n", g_remote_app_name);
    fprintf(fp, "remote_app_cmdline=%s\n", g_remote_app_cmdline);
    fprintf(fp, "remote_app_file=%s\n", g_remote_app_file);
    fprintf(fp, "remote_app_icon=%s\n", g_remote_app_icon);
    fprintf(fp, "remote_app_guid=%s\n", g_remote_app_guid);
    fprintf(fp, "remote_app_working_dir=%s\n", g_remote_app_working_dir);
    fprintf(fp, "remote_app_expand_cmdline=%u\n", g_remote_app_expand_cmdline);
    fprintf(fp, "remote_app_expand_working_dir=%u\n", g_remote_app_expand_working_dir);
    fclose(fp);
    chmod(APP_PROFILE_FILE, 0666);
    main_debug_log_printf("profile_save path=%s", APP_PROFILE_FILE);
    return true;
}

static bool load_connection_profile(void)
{
    FILE* fp;
    char line[256];
    bool loaded = false;

    fp = fopen(APP_PROFILE_FILE, "r");
    if (!fp)
        return false;

    while (fgets(line, sizeof(line), fp))
    {
        char* value;

        trim_line_end(line);
        value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = '\0';

        if (strcmp(line, "host") == 0)
        {
            set_field_text(FIELD_HOST, value);
            loaded = true;
        }
        else if (strcmp(line, "port") == 0)
            set_field_text(FIELD_PORT, value);
        else if (strcmp(line, "username") == 0)
            set_field_text(FIELD_USERNAME, value);
        else if (strcmp(line, "domain") == 0)
            set_field_text(FIELD_DOMAIN, value);
        else if (strcmp(line, "password") == 0)
            set_field_text(FIELD_PASSWORD, value);
        else if (strcmp(line, "width") == 0)
            set_field_text(FIELD_WIDTH, value);
        else if (strcmp(line, "height") == 0)
            set_field_text(FIELD_HEIGHT, value);
        else if (strcmp(line, "scale") == 0)
            set_scale_from_saved_value(value);
        else if (strcmp(line, "rdp_file") == 0)
        {
            snprintf(g_saved_rdp_file_name, sizeof(g_saved_rdp_file_name), "%s", value);
            snprintf(g_fields[FIELD_RDP_FILE].value,
                     sizeof(g_fields[FIELD_RDP_FILE].value), "%s",
                     value[0] ? value : "Manual");
        }
        else if (strcmp(line, "alternate_shell") == 0)
            snprintf(g_alternate_shell, sizeof(g_alternate_shell), "%s", value);
        else if (strcmp(line, "shell_working_directory") == 0)
            snprintf(g_shell_working_directory, sizeof(g_shell_working_directory), "%s", value);
        else if (strcmp(line, "remote_app") == 0)
            g_remote_app_mode = strcmp(value, "0") != 0 && value[0] != '\0';
        else if (strcmp(line, "remote_app_disable_caps_check") == 0)
            g_remote_app_disable_caps_check = strcmp(value, "0") != 0 && value[0] != '\0';
        else if (strcmp(line, "remote_app_program") == 0)
            snprintf(g_remote_app_program, sizeof(g_remote_app_program), "%s", value);
        else if (strcmp(line, "remote_app_name") == 0)
            snprintf(g_remote_app_name, sizeof(g_remote_app_name), "%s", value);
        else if (strcmp(line, "remote_app_cmdline") == 0)
            snprintf(g_remote_app_cmdline, sizeof(g_remote_app_cmdline), "%s", value);
        else if (strcmp(line, "remote_app_file") == 0)
            snprintf(g_remote_app_file, sizeof(g_remote_app_file), "%s", value);
        else if (strcmp(line, "remote_app_icon") == 0)
            snprintf(g_remote_app_icon, sizeof(g_remote_app_icon), "%s", value);
        else if (strcmp(line, "remote_app_guid") == 0)
            snprintf(g_remote_app_guid, sizeof(g_remote_app_guid), "%s", value);
        else if (strcmp(line, "remote_app_working_dir") == 0)
            snprintf(g_remote_app_working_dir, sizeof(g_remote_app_working_dir), "%s", value);
        else if (strcmp(line, "remote_app_expand_cmdline") == 0)
            g_remote_app_expand_cmdline = strcmp(value, "0") != 0 && value[0] != '\0' ? 1u : 0u;
        else if (strcmp(line, "remote_app_expand_working_dir") == 0)
            g_remote_app_expand_working_dir =
                strcmp(value, "0") != 0 && value[0] != '\0' ? 1u : 0u;
    }

    fclose(fp);

    if (loaded)
    {
        g_remember_profile = true;
        set_status("Loaded saved connection");
        main_debug_log_printf("profile_load path=%s", APP_PROFILE_FILE);
    }

    return loaded;
}

static GLuint compile_shader(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    GLint status = GL_FALSE;

    if (!shader)
        return 0;

    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);

    if (status == GL_FALSE)
    {
        GLchar log[512];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "Shader compile failed: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

static GLuint create_program(const char* vertex_source, const char* fragment_source)
{
    GLuint vertex_shader = compile_shader(GL_VERTEX_SHADER, vertex_source);
    GLuint fragment_shader = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    GLuint program = 0;
    GLint status = GL_FALSE;

    if (!vertex_shader || !fragment_shader)
        goto cleanup;

    program = glCreateProgram();
    if (!program)
        goto cleanup;

    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);

    if (status == GL_FALSE)
    {
        GLchar log[512];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "Program link failed: %s\n", log);
        glDeleteProgram(program);
        program = 0;
    }

cleanup:
    if (vertex_shader)
        glDeleteShader(vertex_shader);
    if (fragment_shader)
        glDeleteShader(fragment_shader);

    return program;
}

static void update_surface_size(void)
{
    eglQuerySurface(egl_disp, egl_surf, EGL_WIDTH, &g_surface_width);
    eglQuerySurface(egl_disp, egl_surf, EGL_HEIGHT, &g_surface_height);

    if (g_surface_width <= 0)
        g_surface_width = 720;
    if (g_surface_height <= 0)
        g_surface_height = 720;
}

static void to_ndc(float x, float y, GLfloat* out_x, GLfloat* out_y)
{
    *out_x = (2.0f * x / (float)g_surface_width) - 1.0f;
    *out_y = (2.0f * y / (float)g_surface_height) - 1.0f;
}

static void draw_rect(Rect rect, float r, float g, float b, float a)
{
    GLfloat verts[8];

    to_ndc(rect.x, rect.y, &verts[0], &verts[1]);
    to_ndc(rect.x + rect.w, rect.y, &verts[2], &verts[3]);
    to_ndc(rect.x, rect.y + rect.h, &verts[4], &verts[5]);
    to_ndc(rect.x + rect.w, rect.y + rect.h, &verts[6], &verts[7]);

    glUseProgram(g_rect_program);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUniform4f(g_rect_color_loc, r, g, b, a);
    glEnableVertexAttribArray(g_rect_position_loc);
    glVertexAttribPointer(g_rect_position_loc, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(g_rect_position_loc);
}

static void draw_text(const char* text, float x, float y, float r, float g, float b, float a)
{
    if (!g_font || !text)
        return;

    bbutil_render_text(g_font, text, x, y, r, g, b, a);
}

static void get_field_display_text(const InputField* field, char* out, size_t out_size)
{
    size_t len;

    if (!field || !out || out_size == 0)
        return;

    out[0] = '\0';

    if (!field->secret)
    {
        snprintf(out, out_size, "%s", field->value);
        return;
    }

    len = strlen(field->value);
    if (len >= out_size)
        len = out_size - 1;

    memset(out, '*', len);
    out[len] = '\0';
}

static void draw_masked_text(const InputField* field, float x, float y)
{
    char display[sizeof(field->value)];

    get_field_display_text(field, display, sizeof(display));
    draw_text(display, x, y, 0.95f, 0.95f, 0.95f, 1.0f);
}

static void draw_edit_cursor(const InputField* field, Rect field_rect)
{
    char display[sizeof(field->value)];
    float text_w = 0.0f;
    float cursor_x;

    if (!g_font || !field)
        return;

    get_field_display_text(field, display, sizeof(display));
    bbutil_measure_text(g_font, display, &text_w, NULL);

    cursor_x = field_rect.x + 12.0f + text_w + 4.0f;
    cursor_x = clampf(cursor_x, field_rect.x + 12.0f, field_rect.x + field_rect.w - 10.0f);

    draw_rect((Rect){ cursor_x, field_rect.y + 8.0f, 2.0f, field_rect.h - 16.0f },
              0.96f, 0.98f, 1.0f, 1.0f);
    draw_rect((Rect){ field_rect.x + 2.0f, field_rect.y + field_rect.h - 3.0f,
                      field_rect.w - 4.0f, 2.0f },
              0.30f, 0.82f, 0.94f, 1.0f);
}

static void layout_back_button(bool top)
{
    g_back_rect.x = 16.0f;
    g_back_rect.w = 104.0f;
    g_back_rect.h = 36.0f;
    g_back_rect.y = top ? ((float)g_surface_height - g_back_rect.h - 16.0f) : 24.0f;
}

static float form_base_top_y(void)
{
    return (float)g_surface_height - FORM_TOP_OFFSET;
}

static float form_visible_top_y(void)
{
    return (float)g_surface_height - FORM_VISIBLE_TOP_MARGIN;
}

static float form_scroll_max(void)
{
    float y = form_base_top_y();
    float connect_y;
    float remember_y;
    size_t i;

    for (i = 0; i < FIELD_COUNT; i++)
        y -= FORM_FIELD_HEIGHT + FORM_FIELD_GAP;

    connect_y = y - FORM_CONNECT_TOP_GAP;
    remember_y = connect_y - FORM_REMEMBER_GAP;
    return clampf(FORM_VISIBLE_BOTTOM - remember_y, 0.0f, 10000.0f);
}

static void clamp_form_scroll(void)
{
    g_form_scroll_y = clampf(g_form_scroll_y, 0.0f, form_scroll_max());
}

static void scroll_form_by(float dy)
{
    g_form_scroll_y += dy;
    clamp_form_scroll();
    g_form_trackpad_render_requested = true;
}

static void begin_form_content_clip(void)
{
    const float top = clampf(form_visible_top_y(), FORM_VISIBLE_BOTTOM,
                             (float)g_surface_height);

    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, g_surface_width, (GLsizei)top);
}

static void end_form_content_clip(void)
{
    glDisable(GL_SCISSOR_TEST);
}

static void layout_form(void)
{
    const float form_w = clampf((float)g_surface_width - (2.0f * FORM_MARGIN_X),
                                320.0f, 760.0f);
    const float x = ((float)g_surface_width - form_w) * 0.5f;
    float y;
    size_t i;

    clamp_form_scroll();
    y = form_base_top_y() + g_form_scroll_y;

    for (i = 0; i < ARRAY_COUNT(g_field_rects); i++)
    {
        g_field_rects[i].x = x + FORM_LABEL_WIDTH;
        g_field_rects[i].y = y;
        g_field_rects[i].w = form_w - FORM_LABEL_WIDTH;
        g_field_rects[i].h = FORM_FIELD_HEIGHT;
        y -= FORM_FIELD_HEIGHT + FORM_FIELD_GAP;
    }

    g_connect_rect.x = x + FORM_LABEL_WIDTH;
    g_connect_rect.y = y - FORM_CONNECT_TOP_GAP;
    g_connect_rect.w = clampf(form_w - FORM_LABEL_WIDTH, 180.0f, 360.0f);
    g_connect_rect.h = FORM_CONNECT_HEIGHT;

    g_remember_rect.x = x + FORM_LABEL_WIDTH;
    g_remember_rect.y = g_connect_rect.y - FORM_REMEMBER_GAP;
    g_remember_rect.w = clampf(form_w - FORM_LABEL_WIDTH, 180.0f, 360.0f);
    g_remember_rect.h = FORM_REMEMBER_HEIGHT;

    layout_back_button(false);
}

static Rect form_focus_rect(FormFocusTarget focus)
{
    if (form_focus_is_field(focus))
        return g_field_rects[form_focus_field(focus)];
    if (focus == FORM_FOCUS_CONNECT)
        return g_connect_rect;
    if (focus == FORM_FOCUS_REMEMBER)
        return g_remember_rect;

    return g_field_rects[FIELD_HOST];
}

static void ensure_form_rect_visible(Rect rect)
{
    const float top = form_visible_top_y();
    const float bottom = FORM_VISIBLE_BOTTOM;

    if (rect.y < bottom)
        g_form_scroll_y += bottom - rect.y;
    else if (rect.y + rect.h > top)
        g_form_scroll_y -= (rect.y + rect.h) - top;

    clamp_form_scroll();
}

static void ensure_form_focus_visible(void)
{
    layout_form();
    ensure_form_rect_visible(form_focus_rect(g_form_focus));
}

static void draw_form_focus_outline(Rect rect, bool editing)
{
    const float pad = 3.0f;
    const float thickness = editing ? 3.0f : 2.0f;
    const float r = editing ? 0.30f : 0.18f;
    const float g = editing ? 0.82f : 0.60f;
    const float b = editing ? 0.94f : 0.76f;

    rect.x -= pad;
    rect.y -= pad;
    rect.w += pad * 2.0f;
    rect.h += pad * 2.0f;

    draw_rect((Rect){ rect.x, rect.y, rect.w, thickness }, r, g, b, 1.0f);
    draw_rect((Rect){ rect.x, rect.y + rect.h - thickness, rect.w, thickness }, r, g, b, 1.0f);
    draw_rect((Rect){ rect.x, rect.y, thickness, rect.h }, r, g, b, 1.0f);
    draw_rect((Rect){ rect.x + rect.w - thickness, rect.y, thickness, rect.h }, r, g, b, 1.0f);
}

static void layout_scale_dropdown(void)
{
    const Rect field = g_field_rects[FIELD_SCALE];
    const float option_h = 42.0f;
    const float gap = 2.0f;
    float y = field.y + field.h + 4.0f;
    size_t i;

    for (i = 0; i < ARRAY_COUNT(g_scale_options); i++)
    {
        g_scale_option_rects[i].x = field.x;
        g_scale_option_rects[i].y = y;
        g_scale_option_rects[i].w = field.w;
        g_scale_option_rects[i].h = option_h;
        y += option_h + gap;
    }
}

static void layout_rdp_file_dropdown(void)
{
    const Rect field = g_field_rects[FIELD_RDP_FILE];
    const float option_h = 42.0f;
    const float gap = 2.0f;
    float y = field.y + field.h + 4.0f;
    size_t i;
    const size_t count = rdp_file_option_count();

    for (i = 0; i < count && i < ARRAY_COUNT(g_rdp_file_option_rects); i++)
    {
        g_rdp_file_option_rects[i].x = field.x;
        g_rdp_file_option_rects[i].y = y;
        g_rdp_file_option_rects[i].w = field.w;
        g_rdp_file_option_rects[i].h = option_h;
        y += option_h + gap;
    }
}

static void render_form(void)
{
    size_t i;
    float label_x;
    Rect focus_target;
    Rect focus_visual;
    bool focus_editing;

    layout_form();
    label_x = g_field_rects[0].x - FORM_LABEL_WIDTH;
    focus_target = form_focus_rect(g_form_focus);
    focus_visual = focus_target;
    focus_editing = form_focus_is_field(g_form_focus) && g_form_editing &&
                    form_focus_field(g_form_focus) == g_active_field;

    draw_rect((Rect){ 0.0f, 0.0f, (float)g_surface_width, (float)g_surface_height },
              0.055f, 0.07f, 0.085f, 1.0f);

    draw_text("FreeDRPBB10 PoC", label_x,
              (float)g_surface_height - 62.0f, 0.88f, 0.95f, 1.0f, 1.0f);
    draw_text(g_status_text, label_x, (float)g_surface_height - 96.0f,
              0.63f, 0.76f, 0.83f, 1.0f);

    begin_form_content_clip();

    for (i = 0; i < FIELD_COUNT; i++)
    {
        const bool focused = form_focus_matches_field((FieldId)i);
        const bool editing = focused && g_form_editing && ((FieldId)i == g_active_field);
        Rect field = g_field_rects[i];

        draw_text(g_fields[i].label, label_x, field.y + 16.0f, 0.68f, 0.78f, 0.82f, 1.0f);
        draw_rect(field, editing ? 0.095f : 0.075f, editing ? 0.16f : 0.105f,
                  editing ? 0.20f : 0.125f, 1.0f);
        draw_rect((Rect){ field.x, field.y, field.w, 2.0f },
                  editing ? 0.28f : 0.13f,
                  editing ? 0.78f : 0.27f,
                  editing ? 0.92f : 0.34f, 1.0f);
        draw_masked_text(&g_fields[i], field.x + 12.0f, field.y + 16.0f);
        if ((FieldId)i == FIELD_SCALE || (FieldId)i == FIELD_RDP_FILE)
            draw_text(((FieldId)i == FIELD_SCALE ? g_scale_dropdown_open : g_rdp_file_dropdown_open) ?
                      "^" : "v",
                      field.x + field.w - 24.0f, field.y + 16.0f,
                      0.68f, 0.78f, 0.82f, 1.0f);
        else if (editing)
            draw_edit_cursor(&g_fields[i], field);
    }

    if (g_scale_dropdown_open)
    {
        layout_scale_dropdown();
        for (i = 0; i < ARRAY_COUNT(g_scale_options); i++)
        {
            char text[16];
            Rect option = g_scale_option_rects[i];
            const bool selected = (i == g_scale_focus_index);
            const bool current = (i == g_scale_index);

            draw_rect(option, selected ? 0.14f : (current ? 0.10f : 0.075f),
                      selected ? 0.30f : (current ? 0.18f : 0.105f),
                      selected ? 0.26f : (current ? 0.20f : 0.125f), 1.0f);
            snprintf(text, sizeof(text), "%d%%", g_scale_options[i]);
            draw_text(text, option.x + 12.0f, option.y + 13.0f,
                      selected ? 0.96f : 0.88f, 0.96f, selected ? 0.88f : 0.92f, 1.0f);
        }
    }

    if (g_rdp_file_dropdown_open)
    {
        const size_t count = rdp_file_option_count();

        layout_rdp_file_dropdown();
        for (i = 0; i < count && i < ARRAY_COUNT(g_rdp_file_option_rects); i++)
        {
            char text[48];
            Rect option = g_rdp_file_option_rects[i];
            const bool selected = (i == g_rdp_file_focus_index);
            const bool current = (i == g_rdp_file_index);

            draw_rect(option, selected ? 0.14f : (current ? 0.10f : 0.075f),
                      selected ? 0.30f : (current ? 0.18f : 0.105f),
                      selected ? 0.26f : (current ? 0.20f : 0.125f), 1.0f);
            format_compact_text(rdp_file_option_name(i), text, sizeof(text), 42u);
            draw_text(text, option.x + 12.0f, option.y + 13.0f,
                      selected ? 0.96f : 0.88f, 0.96f, selected ? 0.88f : 0.92f, 1.0f);
        }
    }

    draw_rect(g_connect_rect,
              0.18f, 0.50f, 0.38f, 1.0f);
    draw_text("Connect", g_connect_rect.x + 18.0f, g_connect_rect.y + 18.0f,
              0.96f, 1.0f, 0.98f, 1.0f);

    draw_rect((Rect){ g_remember_rect.x, g_remember_rect.y, 26.0f, 26.0f },
              g_remember_profile ? 0.18f : 0.075f,
              g_remember_profile ? 0.50f : 0.105f,
              g_remember_profile ? 0.38f : 0.125f, 1.0f);
    if (g_remember_profile)
        draw_text("x", g_remember_rect.x + 8.0f, g_remember_rect.y + 8.0f,
                  0.96f, 1.0f, 0.98f, 1.0f);
    draw_text("Remember", g_remember_rect.x + 38.0f, g_remember_rect.y + 10.0f,
              0.74f, 0.84f, 0.86f, 1.0f);

    draw_form_focus_outline(focus_visual, focus_editing);
    end_form_content_clip();
}

static void render_status_screen(const char* title)
{
    layout_back_button(false);

    draw_rect((Rect){ 0.0f, 0.0f, (float)g_surface_width, (float)g_surface_height },
              0.055f, 0.07f, 0.085f, 1.0f);
    draw_text(title, 44.0f, (float)g_surface_height - 72.0f,
              0.88f, 0.95f, 1.0f, 1.0f);
    draw_text(g_status_text, 44.0f, (float)g_surface_height - 116.0f,
              0.72f, 0.82f, 0.86f, 1.0f);

    draw_rect(g_back_rect, 0.17f, 0.20f, 0.23f, 1.0f);
    draw_text("Back", g_back_rect.x + 24.0f, g_back_rect.y + 12.0f,
              0.95f, 0.97f, 0.98f, 1.0f);
}

static void draw_loading_spinner(void)
{
    const float cx = (float)g_surface_width * 0.5f;
    const float cy = (float)g_surface_height * 0.5f;
    const float radius = 30.0f;
    const float dot = 7.0f;
    const unsigned int active =
        (unsigned int)((monotonic_milliseconds() / LOADING_SPINNER_STEP_MS) %
                       LOADING_SPINNER_SEGMENTS);
    unsigned int i;

    for (i = 0; i < LOADING_SPINNER_SEGMENTS; i++)
    {
        const float angle = ((float)i / (float)LOADING_SPINNER_SEGMENTS) *
                            (PI_F * 2.0f) - (PI_F * 0.5f);
        const unsigned int age =
            (active + LOADING_SPINNER_SEGMENTS - i) % LOADING_SPINNER_SEGMENTS;
        const float intensity = 0.22f + (0.72f * (float)(LOADING_SPINNER_SEGMENTS - age)) /
                                        (float)LOADING_SPINNER_SEGMENTS;
        const float x = cx + cosf(angle) * radius;
        const float y = cy + sinf(angle) * radius;

        draw_rect((Rect){ x - (dot * 0.5f), y - (dot * 0.5f), dot, dot },
                  intensity * 0.75f, intensity * 0.88f, intensity, 1.0f);
    }
}

static Rect calculate_viewport(int image_w, int image_h)
{
    Rect viewport = { 0.0f, 0.0f, (float)g_surface_width, (float)g_surface_height };
    float screen_aspect;
    float image_aspect;

    if (image_w <= 0 || image_h <= 0)
        return viewport;

    screen_aspect = (float)g_surface_width / (float)g_surface_height;
    image_aspect = (float)image_w / (float)image_h;

    if (image_aspect > screen_aspect)
    {
        viewport.w = (float)g_surface_width;
        viewport.h = viewport.w / image_aspect;
        viewport.x = 0.0f;
        viewport.y = ((float)g_surface_height - viewport.h) * 0.5f;
    }
    else
    {
        viewport.h = (float)g_surface_height;
        viewport.w = viewport.h * image_aspect;
        viewport.x = ((float)g_surface_width - viewport.w) * 0.5f;
        viewport.y = 0.0f;
    }

    return viewport;
}

static void draw_rdp_texture(Rect viewport)
{
    GLfloat verts[8];
    GLfloat tex[8] = {
        0.0f, 1.0f,
        1.0f, 1.0f,
        0.0f, 0.0f,
        1.0f, 0.0f,
    };

    to_ndc(viewport.x, viewport.y, &verts[0], &verts[1]);
    to_ndc(viewport.x + viewport.w, viewport.y, &verts[2], &verts[3]);
    to_ndc(viewport.x, viewport.y + viewport.h, &verts[4], &verts[5]);
    to_ndc(viewport.x + viewport.w, viewport.y + viewport.h, &verts[6], &verts[7]);

    glUseProgram(g_texture_program);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_rdp_texture);
    glUniform1i(g_texture_sampler_loc, 0);

    glEnableVertexAttribArray(g_texture_position_loc);
    glVertexAttribPointer(g_texture_position_loc, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(g_texture_coord_loc);
    glVertexAttribPointer(g_texture_coord_loc, 2, GL_FLOAT, GL_FALSE, 0, tex);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(g_texture_coord_loc);
    glDisableVertexAttribArray(g_texture_position_loc);
}

static int float_to_nearest_int(float value)
{
    return (int)(value + 0.5f);
}

static void sync_rdp_pointer_ints(void)
{
    if (g_rdp_frame_width <= 0 || g_rdp_frame_height <= 0)
        return;

    g_rdp_pointer_xf = clampf(g_rdp_pointer_xf, 0.0f,
                              (float)(g_rdp_frame_width - 1));
    g_rdp_pointer_yf = clampf(g_rdp_pointer_yf, 0.0f,
                              (float)(g_rdp_frame_height - 1));
    g_rdp_pointer_x = clampi(float_to_nearest_int(g_rdp_pointer_xf),
                             0, g_rdp_frame_width - 1);
    g_rdp_pointer_y = clampi(float_to_nearest_int(g_rdp_pointer_yf),
                             0, g_rdp_frame_height - 1);
}

static bool ensure_rdp_pointer_initialized(void)
{
    if (g_rdp_frame_width <= 0 || g_rdp_frame_height <= 0)
        return false;

    if (!g_rdp_pointer_initialized)
    {
        g_rdp_pointer_xf = (float)(g_rdp_frame_width - 1) * 0.5f;
        g_rdp_pointer_yf = (float)(g_rdp_frame_height - 1) * 0.5f;
        g_rdp_pointer_initialized = true;
        main_debug_log_printf("touchpad_pointer_init x=%d y=%d size=%dx%d",
                              float_to_nearest_int(g_rdp_pointer_xf),
                              float_to_nearest_int(g_rdp_pointer_yf),
                              g_rdp_frame_width, g_rdp_frame_height);
    }

    sync_rdp_pointer_ints();
    return true;
}

static bool send_rdp_pointer_move(void)
{
    const uint64_t now_ms = monotonic_milliseconds();
    unsigned int flags = RDP_MOUSE_MOVE;

    if (!g_rdp || !ensure_rdp_pointer_initialized())
        return false;

    if (g_left_drag_active)
        flags |= RDP_MOUSE_LEFT_DOWN;

    if (!rdp_client_send_mouse(g_rdp, flags, g_rdp_pointer_x, g_rdp_pointer_y))
    {
        set_status("Input queue busy");
        return false;
    }

    g_pending_remote_pointer_move = false;
    g_last_remote_pointer_move_ms = now_ms;
    return true;
}

static void schedule_rdp_pointer_move(void)
{
    const uint64_t now_ms = monotonic_milliseconds();

    if (g_last_remote_pointer_move_ms == 0 ||
        now_ms - g_last_remote_pointer_move_ms >= TOUCHPAD_REMOTE_MOVE_INTERVAL_MS)
    {
        send_rdp_pointer_move();
    }
    else
    {
        g_pending_remote_pointer_move = true;
    }
}

static void flush_pending_rdp_pointer_move(bool force)
{
    const uint64_t now_ms = monotonic_milliseconds();

    if (!g_pending_remote_pointer_move)
        return;
    if (!force && g_last_remote_pointer_move_ms != 0 &&
        now_ms - g_last_remote_pointer_move_ms < TOUCHPAD_REMOTE_MOVE_INTERVAL_MS)
        return;

    send_rdp_pointer_move();
}

static bool rdp_pointer_to_screen(float* out_x, float* out_y)
{
    float nx;
    float ny;

    if (!out_x || !out_y || !ensure_rdp_pointer_initialized())
        return false;
    if (g_rdp_viewport.w <= 0.0f || g_rdp_viewport.h <= 0.0f)
        return false;

    nx = (g_rdp_frame_width > 1) ?
         ((float)g_rdp_pointer_x / (float)(g_rdp_frame_width - 1)) : 0.0f;
    ny = (g_rdp_frame_height > 1) ?
         ((float)g_rdp_pointer_y / (float)(g_rdp_frame_height - 1)) : 0.0f;

    *out_x = g_rdp_viewport.x + (nx * g_rdp_viewport.w);
    *out_y = g_rdp_viewport.y + ((1.0f - ny) * g_rdp_viewport.h);
    return true;
}

static void reset_screen_pointer_state(void)
{
    g_screen_pointer_button_down = false;
    g_screen_pointer_moved_while_down = false;
    g_screen_pointer_right_click_sent = false;
    g_screen_pointer_have_position = false;
    g_screen_pointer_last_x = 0;
    g_screen_pointer_last_y = 0;
    g_screen_pointer_last_buttons = 0;
    g_screen_pointer_down_ms = 0;
    g_screen_pointer_press_dx = 0.0f;
    g_screen_pointer_press_dy = 0.0f;
    g_screen_pointer_sym_drag_active = false;
}

static void draw_rdp_pointer(void)
{
    float x = 0.0f;
    float y = 0.0f;
    const float outer = 23.0f;
    const float inner = 17.0f;

    if (!rdp_pointer_to_screen(&x, &y))
        return;

    draw_rect((Rect){ x - (outer * 0.5f), y - 2.0f, outer, 4.0f },
              0.0f, 0.0f, 0.0f, 0.86f);
    draw_rect((Rect){ x - 2.0f, y - (outer * 0.5f), 4.0f, outer },
              0.0f, 0.0f, 0.0f, 0.86f);
    draw_rect((Rect){ x - (inner * 0.5f), y - 1.0f, inner, 2.0f },
              1.0f, 1.0f, 1.0f, 0.96f);
    draw_rect((Rect){ x - 1.0f, y - (inner * 0.5f), 2.0f, inner },
              1.0f, 1.0f, 1.0f, 0.96f);
}

static void draw_modifier_indicator_box(Rect box)
{
    draw_rect(box, 0.0f, 0.0f, 0.0f, 0.82f);
}

static void draw_modifier_indicator_text(Rect box, const char* text)
{
    const float pad = 4.0f;
    float text_w = 0.0f;
    float text_h = 0.0f;
    float x;
    float y;

    if (g_font)
        bbutil_measure_text(g_font, text, &text_w, &text_h);

    x = box.x + ((box.w - text_w) * 0.5f);
    y = box.y + ((box.h - text_h) * 0.5f);

    if (text_w > 0.0f && text_w <= box.w - (2.0f * pad))
        x = clampf(x, box.x + pad, box.x + box.w - pad - text_w);
    if (text_h > 0.0f && text_h <= box.h - (2.0f * pad))
        y = clampf(y, box.y + pad, box.y + box.h - pad - text_h);

    draw_text(text, x, y, 1.0f, 1.0f, 1.0f, 1.0f);
}

static void draw_shift_indicator_arrow(Rect box)
{
    static const unsigned char pixels[5][5] = {
        { 0, 0, 1, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 1, 0, 1, 0, 1 },
        { 0, 1, 1, 1, 0 },
        { 0, 0, 1, 0, 0 },
    };
    const float glyph = 20.0f;
    const float cell = glyph / 5.0f;
    const float gap = 0.6f;
    const float x0 = box.x + ((box.w - glyph) * 0.5f);
    const float y0 = box.y + ((box.h - glyph) * 0.5f);
    int row;
    int col;

    for (row = 0; row < 5; ++row)
    {
        for (col = 0; col < 5; ++col)
        {
            if (!pixels[row][col])
                continue;

            draw_rect((Rect){ x0 + ((float)col * cell) + gap,
                              y0 + ((float)row * cell) + gap,
                              cell - (2.0f * gap),
                              cell - (2.0f * gap) },
                      1.0f, 1.0f, 1.0f, 1.0f);
        }
    }
}

static void draw_modifier_indicator(Rect* cursor, char label)
{
    Rect box = *cursor;

    draw_modifier_indicator_box(box);

    if (label == '^')
        draw_shift_indicator_arrow(box);
    else
    {
        char text[2] = { label, '\0' };
        draw_modifier_indicator_text(box, text);
    }

    cursor->y += MODIFIER_INDICATOR_SIZE + MODIFIER_INDICATOR_GAP;
}

static void draw_modifier_indicators(void)
{
    const bool shift_active = g_local_left_shift_down || g_local_right_shift_down ||
                              g_pending_shift_once;
    const bool alt_active = g_local_left_alt_down || g_local_right_alt_down ||
                            g_pending_alt_once || g_remote_alt_tab_hold;
    const bool sym_active = g_local_sym_down || g_pending_sym_once ||
                            g_touch_sym_drag_active ||
                            g_screen_pointer_sym_drag_active;
    Rect cursor;
    char label = '\0';

    if (!shift_active && !alt_active && !sym_active)
        return;

    cursor.x = (float)g_surface_width - MODIFIER_INDICATOR_MARGIN -
               MODIFIER_INDICATOR_SIZE;
    cursor.y = (float)g_surface_height - MODIFIER_INDICATOR_MARGIN -
               MODIFIER_INDICATOR_SIZE;
    cursor.w = MODIFIER_INDICATOR_SIZE;
    cursor.h = MODIFIER_INDICATOR_SIZE;

    if (g_modifier_indicator_last == '^' && shift_active)
        label = '^';
    else if (sym_active && alt_active)
    {
        Rect sym_box = cursor;
        sym_box.x -= MODIFIER_INDICATOR_SIZE + MODIFIER_INDICATOR_GAP;
        draw_modifier_indicator(&sym_box, 'S');
        draw_modifier_indicator(&cursor, 'A');
        return;
    }
    else if (g_modifier_indicator_last == 'A' && alt_active)
        label = 'A';
    else if (g_modifier_indicator_last == 'S' && sym_active)
        label = 'S';
    else if (shift_active)
        label = '^';
    else if (alt_active)
        label = 'A';
    else if (sym_active)
        label = 'S';

    if (label)
        draw_modifier_indicator(&cursor, label);
}

static bool checked_upload_geometry(int width, int height, int stride,
                                    size_t* row_bytes, size_t* total_bytes)
{
    size_t checked_row_bytes;

    if (width <= 0 || height <= 0 || stride <= 0)
        return false;
    if (width > RDP_MAX_DIMENSION || height > RDP_MAX_DIMENSION)
        return false;
    if (width > (int)g_max_texture_size || height > (int)g_max_texture_size)
        return false;
    if ((size_t)width > SIZE_MAX / 4u)
        return false;

    checked_row_bytes = (size_t)width * 4u;
    if ((size_t)stride < checked_row_bytes)
        return false;
    if ((size_t)height > SIZE_MAX / checked_row_bytes)
        return false;
    if (((size_t)width * (size_t)height) > (size_t)RDP_MAX_PIXELS)
        return false;

    if (row_bytes)
        *row_bytes = checked_row_bytes;
    if (total_bytes)
        *total_bytes = checked_row_bytes * (size_t)height;
    return true;
}

static bool upload_rdp_frame_if_needed(void)
{
    const unsigned char* pixels = NULL;
    int width = 0;
    int height = 0;
    int stride = 0;
    unsigned int generation = 0;
    bool copied_frame = false;
    size_t row_bytes = 0;
    size_t needed = 0;
    int row;

    if (!g_rdp)
        return false;

    if (!rdp_client_lock_frame(g_rdp, &pixels, &width, &height, &stride, &generation))
        return false;

    if (pixels && width > 0 && height > 0 && generation != g_uploaded_generation)
    {
        if (!checked_upload_geometry(width, height, stride, &row_bytes, &needed))
        {
            rdp_client_unlock_frame(g_rdp);
            g_uploaded_generation = generation;
            g_rdp_frame_width = 0;
            g_rdp_frame_height = 0;
            set_status("Unsupported RDP frame size");
            return false;
        }

        if (g_frame_upload_buffer_size < needed)
        {
            unsigned char* next_buffer = (unsigned char*)realloc(g_frame_upload_buffer, needed);
            if (!next_buffer)
            {
                rdp_client_unlock_frame(g_rdp);
                set_status("Out of memory for frame upload");
                return g_rdp_frame_width > 0 && g_rdp_frame_height > 0;
            }

            g_frame_upload_buffer = next_buffer;
            g_frame_upload_buffer_size = needed;
        }

        for (row = 0; row < height; row++)
        {
            memcpy(g_frame_upload_buffer + ((size_t)row * row_bytes),
                   pixels + ((size_t)row * (size_t)stride),
                   row_bytes);
        }

        g_rdp_frame_width = width;
        g_rdp_frame_height = height;
        copied_frame = true;
    }

    rdp_client_unlock_frame(g_rdp);

    if (copied_frame)
    {
        GLenum gl_error;
        bool resized_texture = false;

        glBindTexture(GL_TEXTURE_2D, g_rdp_texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        while (glGetError() != GL_NO_ERROR)
            ;

        if (g_texture_width != width || g_texture_height != height)
        {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, g_frame_upload_buffer);
            resized_texture = true;
        }
        else
        {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            GL_RGBA, GL_UNSIGNED_BYTE, g_frame_upload_buffer);
        }

        gl_error = glGetError();
        if (gl_error != GL_NO_ERROR)
        {
            g_texture_width = 0;
            g_texture_height = 0;
            g_uploaded_generation = generation;
            g_rdp_frame_width = 0;
            g_rdp_frame_height = 0;
            set_status("OpenGL frame upload failed");
            fprintf(stderr, "OpenGL frame upload failed: 0x%04x\n", (unsigned int)gl_error);
            return false;
        }

        if (resized_texture)
        {
            g_texture_width = width;
            g_texture_height = height;
        }
        g_uploaded_generation = generation;
    }

    return g_rdp_frame_width > 0 && g_rdp_frame_height > 0;
}

static void render_rdp(void)
{
    const bool has_frame = upload_rdp_frame_if_needed();

    draw_rect((Rect){ 0.0f, 0.0f, (float)g_surface_width, (float)g_surface_height },
              0.0f, 0.0f, 0.0f, 1.0f);

    if (has_frame)
    {
        g_rdp_viewport = calculate_viewport(g_rdp_frame_width, g_rdp_frame_height);
        draw_rdp_texture(g_rdp_viewport);
        draw_rdp_pointer();
    }
    else
    {
        draw_loading_spinner();
    }

    draw_modifier_indicators();
}

static void render_back_toast(void)
{
    char text[48];
    const int remaining = back_toast_remaining_seconds();
    const float toast_w = clampf((float)g_surface_width - 96.0f, 240.0f, 330.0f);
    const float toast_h = 40.0f;
    Rect toast;

    if (g_mode == APP_MODE_FORM || remaining <= 0)
        return;

    snprintf(text, sizeof(text), "Back again: disconnect (%d)", remaining);

    toast.x = ((float)g_surface_width - toast_w) * 0.5f;
    toast.y = 24.0f;
    toast.w = toast_w;
    toast.h = toast_h;

    draw_rect(toast, 0.03f, 0.045f, 0.055f, 0.92f);
    draw_rect((Rect){ toast.x, toast.y + toast.h - 2.0f, toast.w, 2.0f },
              0.20f, 0.66f, 0.88f, 1.0f);
    draw_text(text, toast.x + 14.0f, toast.y + 12.0f,
              0.94f, 0.98f, 1.0f, 1.0f);
}

static void refresh_rdp_state(void)
{
    RdpClientState state;
    char status[sizeof(g_status_text)];

    poll_stopping_rdp();

    if (!g_rdp)
        return;

    state = rdp_client_get_state(g_rdp, status, sizeof(status));
    set_status(status);

    if (cleanup_finished_rdp_session(state, status))
        return;

    if (state == RDP_CLIENT_STATE_CONNECTED)
        g_mode = APP_MODE_RDP;
    else if (state == RDP_CLIENT_STATE_CONNECTING)
        g_mode = APP_MODE_CONNECTING;
    else if (state == RDP_CLIENT_STATE_FAILED || state == RDP_CLIENT_STATE_DISCONNECTED)
        g_mode = APP_MODE_ERROR;
}

static void render(void)
{
    update_surface_size();
    refresh_rdp_state();

    glViewport(0, 0, g_surface_width, g_surface_height);
    glDisable(GL_DEPTH_TEST);
    glClear(GL_COLOR_BUFFER_BIT);

    switch (g_mode)
    {
        case APP_MODE_FORM:
            render_form();
            break;
        case APP_MODE_CONNECTING:
            render_status_screen("Connecting");
            break;
        case APP_MODE_RDP:
            render_rdp();
            break;
        case APP_MODE_ERROR:
        default:
            render_status_screen("Connection stopped");
            break;
    }

    render_back_toast();
    bbutil_swap();
}

static bool parse_uint_field(FieldId field, int min_v, int max_v, int* out_value,
                             bool clamp_out_of_range)
{
    char* end = NULL;
    long value;

    errno = 0;
    value = strtol(g_fields[field].value, &end, 10);

    if (end == g_fields[field].value || *end != '\0' || errno == ERANGE ||
        value < 0 || value > INT_MAX)
        return false;

    if (value < min_v || value > max_v)
    {
        if (!clamp_out_of_range)
            return false;
        value = clampi((int)value, min_v, max_v);
    }

    *out_value = (int)value;
    snprintf(g_fields[field].value, sizeof(g_fields[field].value), "%d", *out_value);
    return true;
}

static bool clamp_desktop_size(int* width, int* height)
{
    const int max_dimension = clampi((int)g_max_texture_size, 320, RDP_MAX_DIMENSION);
    bool clamped = false;
    int next_width = clampi(*width, 320, max_dimension);
    int next_height = clampi(*height, 240, max_dimension);
    const long pixels = (long)next_width * (long)next_height;

    if (next_width != *width || next_height != *height)
        clamped = true;

    if (pixels > RDP_MAX_PIXELS)
    {
        const float scale = sqrtf((float)RDP_MAX_PIXELS / (float)pixels);
        next_width = clampi((int)((float)next_width * scale), 320, max_dimension);
        next_height = clampi((int)((float)next_height * scale), 240, max_dimension);
        clamped = true;
    }

    *width = next_width;
    *height = next_height;
    snprintf(g_fields[FIELD_WIDTH].value, sizeof(g_fields[FIELD_WIDTH].value), "%d", *width);
    snprintf(g_fields[FIELD_HEIGHT].value, sizeof(g_fields[FIELD_HEIGHT].value), "%d", *height);
    return clamped;
}

static void release_active_rdp_touch(void)
{
    if (g_rdp && g_left_drag_active)
        rdp_client_send_mouse(g_rdp, RDP_MOUSE_LEFT_UP,
                              g_rdp_pointer_x, g_rdp_pointer_y);

    memset(g_touch_points, 0, sizeof(g_touch_points));
    g_touch_mode = RDP_TOUCH_MODE_NONE;
    g_primary_touch_id = TOUCH_ID_INVALID;
    g_touch_suppress_until_release = false;
    g_pointer_gesture_moved = false;
    g_long_press_sent = false;
    g_left_drag_active = false;
    g_touch_sym_drag_active = false;
    g_pending_remote_pointer_move = false;
    reset_screen_pointer_state();
}

static void release_active_rdp_keyboard(void)
{
    bool ok = true;

    if (!g_rdp)
        return;

    if (g_remote_left_alt_down || g_remote_alt_tab_hold)
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_ALT,
                                            false, false) && ok;
    if (g_remote_right_alt_down)
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_ALT,
                                            true, false) && ok;
    if (g_remote_left_shift_down)
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT,
                                            false, false) && ok;
    if (g_remote_right_shift_down)
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_RIGHT_SHIFT,
                                            false, false) && ok;

    ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_CTRL,
                                        false, false) && ok;
    ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_CTRL,
                                        true, false) && ok;

    main_debug_log_printf("rdp_keyboard_release_before_stop ok=%s left_alt=%s right_alt=%s alt_tab=%s left_shift=%s right_shift=%s",
                          ok ? "true" : "false",
                          g_remote_left_alt_down ? "true" : "false",
                          g_remote_right_alt_down ? "true" : "false",
                          g_remote_alt_tab_hold ? "true" : "false",
                          g_remote_left_shift_down ? "true" : "false",
                          g_remote_right_shift_down ? "true" : "false");

    g_remote_left_alt_down = false;
    g_remote_right_alt_down = false;
    g_remote_alt_tab_hold = false;
    g_remote_left_shift_down = false;
    g_remote_right_shift_down = false;
}

static void reset_rdp_view_state(void)
{
    g_uploaded_generation = 0;
    free(g_frame_upload_buffer);
    g_frame_upload_buffer = NULL;
    g_frame_upload_buffer_size = 0;
    g_texture_width = 0;
    g_texture_height = 0;
    g_rdp_frame_width = 0;
    g_rdp_frame_height = 0;
    memset(g_touch_points, 0, sizeof(g_touch_points));
    g_touch_mode = RDP_TOUCH_MODE_NONE;
    g_primary_touch_id = TOUCH_ID_INVALID;
    g_touch_suppress_until_release = false;
    g_pointer_gesture_moved = false;
    g_long_press_sent = false;
    g_left_drag_active = false;
    g_touch_sym_drag_active = false;
    g_pointer_down_ms = 0;
    g_scroll_last_x = 0.0f;
    g_scroll_last_y = 0.0f;
    g_scroll_accum_x = 0.0f;
    g_scroll_accum_y = 0.0f;
    g_pending_remote_pointer_move = false;
    g_last_remote_pointer_move_ms = 0;
    reset_screen_pointer_state();
    g_rdp_pointer_initialized = false;
    g_rdp_pointer_xf = 0.0f;
    g_rdp_pointer_yf = 0.0f;
    g_rdp_pointer_x = 0;
    g_rdp_pointer_y = 0;
    g_local_left_alt_down = false;
    g_local_right_alt_down = false;
    g_local_left_shift_down = false;
    g_local_right_shift_down = false;
    g_local_sym_down = false;
    g_local_alt_consumed = false;
    g_local_shift_consumed = false;
    g_local_sym_consumed = false;
    g_pending_alt_once = false;
    g_pending_shift_once = false;
    g_pending_sym_once = false;
    g_ignore_os_alt_modifier = false;
    g_remote_hangul_mode = false;
    g_remote_left_alt_down = false;
    g_remote_right_alt_down = false;
    g_remote_alt_tab_hold = false;
    g_remote_left_shift_down = false;
    g_remote_right_shift_down = false;
    clear_back_toast();
}

static void stop_rdp_session(void)
{
    if (g_rdp)
    {
        release_active_rdp_touch();
        release_active_rdp_keyboard();
        rdp_client_stop(g_rdp);
        rdp_client_destroy(g_rdp);
        g_rdp = NULL;
    }

    if (g_stopping_rdp)
    {
        rdp_client_stop(g_stopping_rdp);
        rdp_client_destroy(g_stopping_rdp);
        g_stopping_rdp = NULL;
    }

    reset_rdp_view_state();
}

static void poll_stopping_rdp(void)
{
    if (!g_stopping_rdp)
        return;

    if (!rdp_client_try_join(g_stopping_rdp))
        return;

    rdp_client_destroy(g_stopping_rdp);
    g_stopping_rdp = NULL;

    if (g_mode == APP_MODE_FORM)
        set_status("Enter connection details");
}

static bool cleanup_finished_rdp_session(RdpClientState state, const char* status)
{
    if (!g_rdp || (state != RDP_CLIENT_STATE_DISCONNECTED &&
                   state != RDP_CLIENT_STATE_FAILED))
        return false;

    if (!rdp_client_try_join(g_rdp))
        return false;

    main_debug_log_printf("rdp_session_finished state=%d status=\"%s\" mode=%d",
                          (int)state, status ? status : "", (int)g_mode);

    rdp_client_destroy(g_rdp);
    g_rdp = NULL;
    reset_rdp_view_state();

    if (state == RDP_CLIENT_STATE_DISCONNECTED)
    {
        set_status("Enter connection details");
        g_mode = APP_MODE_FORM;
    }
    else
    {
        set_status((status && status[0]) ? status : "Connection failed");
        g_mode = APP_MODE_ERROR;
    }

    return true;
}

static void begin_rdp_session_stop(void)
{
    if (g_rdp)
    {
        release_active_rdp_touch();
        release_active_rdp_keyboard();
        rdp_client_request_stop(g_rdp);
        g_stopping_rdp = g_rdp;
        g_rdp = NULL;
    }

    reset_rdp_view_state();
}

static void return_to_form(void)
{
    begin_rdp_session_stop();
    virtualkeyboard_hide();
    clear_back_toast();
    set_status(g_stopping_rdp ? "Stopping previous session" : "Enter connection details");
    g_mode = APP_MODE_FORM;
}

static void handle_navigator_back(void)
{
    const bool toast_active = back_toast_active();

    main_debug_log_printf("back_request mode=%d toast_active=%s",
                          (int)g_mode, toast_active ? "true" : "false");

    if (g_mode == APP_MODE_FORM)
    {
        if (g_scale_dropdown_open)
        {
            g_scale_dropdown_open = false;
            main_debug_log_printf("back_action close_scale_dropdown");
            return;
        }
        if (g_rdp_file_dropdown_open)
        {
            g_rdp_file_dropdown_open = false;
            main_debug_log_printf("back_action close_rdp_file_dropdown");
            return;
        }

        g_exit_application = 1;
        main_debug_log_printf("back_action exit_app");
        return;
    }

    if (toast_active)
    {
        main_debug_log_printf("back_action disconnect_to_form");
        return_to_form();
        return;
    }

    main_debug_log_printf("back_action show_disconnect_toast seconds=%d",
                          BACK_TOAST_SECONDS);
    show_back_toast();
}

static void start_connection(void)
{
    RdpClientConfig config;
    int port = 3389;
    int width = DEFAULT_RDP_WIDTH;
    int height = DEFAULT_RDP_HEIGHT;
    int scale = DEFAULT_RDP_SCALE;
    bool desktop_size_clamped = false;
    bool profile_save_failed = false;

    refresh_rdp_file_list();
    if (!ensure_selected_rdp_file_loaded())
    {
        return;
    }

    if (g_fields[FIELD_HOST].value[0] == '\0')
    {
        set_status("Server is required");
        return;
    }
    if (g_fields[FIELD_USERNAME].value[0] == '\0')
    {
        set_status("User is required");
        return;
    }

    poll_stopping_rdp();
    if (g_stopping_rdp)
    {
        set_status("Waiting for previous session to stop");
        return;
    }

    if (!parse_uint_field(FIELD_PORT, 1, 65535, &port, false))
    {
        set_status("Port must be between 1 and 65535");
        return;
    }

    if (!parse_uint_field(FIELD_WIDTH, 320, 4096, &width, true) ||
        !parse_uint_field(FIELD_HEIGHT, 240, 4096, &height, true))
    {
        set_status("Width and height must be numbers");
        return;
    }

    desktop_size_clamped = clamp_desktop_size(&width, &height);
    if (g_scale_index < ARRAY_COUNT(g_scale_options))
        scale = g_scale_options[g_scale_index];

    g_scale_dropdown_open = false;
    g_rdp_file_dropdown_open = false;
    clear_back_toast();
    virtualkeyboard_hide();
    stop_rdp_session();

    memset(&config, 0, sizeof(config));
    snprintf(config.host, sizeof(config.host), "%s", g_fields[FIELD_HOST].value);
    snprintf(config.username, sizeof(config.username), "%s", g_fields[FIELD_USERNAME].value);
    snprintf(config.domain, sizeof(config.domain), "%s", g_fields[FIELD_DOMAIN].value);
    snprintf(config.password, sizeof(config.password), "%s", g_fields[FIELD_PASSWORD].value);
    snprintf(config.alternate_shell, sizeof(config.alternate_shell), "%s", g_alternate_shell);
    snprintf(config.shell_working_directory, sizeof(config.shell_working_directory), "%s",
             g_shell_working_directory);
    config.remote_app = g_remote_app_mode || g_remote_app_program[0] != '\0';
    config.remote_app_disable_caps_check = g_remote_app_disable_caps_check;
    snprintf(config.remote_app_program, sizeof(config.remote_app_program), "%s",
             g_remote_app_program);
    snprintf(config.remote_app_name, sizeof(config.remote_app_name), "%s",
             g_remote_app_name);
    snprintf(config.remote_app_cmdline, sizeof(config.remote_app_cmdline), "%s",
             g_remote_app_cmdline);
    snprintf(config.remote_app_file, sizeof(config.remote_app_file), "%s",
             g_remote_app_file);
    snprintf(config.remote_app_icon, sizeof(config.remote_app_icon), "%s",
             g_remote_app_icon);
    snprintf(config.remote_app_guid, sizeof(config.remote_app_guid), "%s",
             g_remote_app_guid);
    snprintf(config.remote_app_working_dir, sizeof(config.remote_app_working_dir), "%s",
             g_remote_app_working_dir);
    config.remote_app_expand_cmdline = g_remote_app_expand_cmdline;
    config.remote_app_expand_working_dir = g_remote_app_expand_working_dir;
    config.port = port;
    config.width = width;
    config.height = height;
    config.scale = scale;

    if (g_remember_profile && !save_connection_profile())
        profile_save_failed = true;

    g_rdp = rdp_client_create();
    if (!g_rdp)
    {
        rdp_client_config_clear(&config);
        if (!g_remember_profile)
            clear_password_field();
        set_status("Could not allocate RDP client");
        g_mode = APP_MODE_ERROR;
        return;
    }

    if (!rdp_client_start(g_rdp, &config))
    {
        char status[sizeof(g_status_text)];
        rdp_client_config_clear(&config);
        if (!g_remember_profile)
            clear_password_field();
        rdp_client_get_state(g_rdp, status, sizeof(status));
        set_status(status);
        g_mode = APP_MODE_ERROR;
        return;
    }

    rdp_client_config_clear(&config);
    if (!g_remember_profile)
        clear_password_field();

    if (profile_save_failed)
        set_status("Could not save profile; connecting");
    else if (g_remember_profile)
        set_status("Saved profile; connecting");
    else
    set_status(desktop_size_clamped ? "Resolution clamped; connecting" :
                                          "Connecting to RDP server");
    g_mode = APP_MODE_CONNECTING;
}

static void reset_form_trackpad_navigation(void)
{
    g_form_trackpad_y_accum = 0.0f;
    g_form_trackpad_next_nav_ms = 0;
    g_form_trackpad_pending_steps = 0;
}

static void move_form_focus(int direction);

static void begin_form_field_edit(FieldId field, bool show_keyboard)
{
    if (field < FIELD_HOST || field >= FIELD_COUNT)
        return;

    g_form_focus = form_focus_from_field(field);
    g_active_field = field;
    g_form_editing = true;
    reset_form_trackpad_navigation();
    ensure_form_focus_visible();

    if (field == FIELD_SCALE)
    {
        g_scale_focus_index = g_scale_index;
        g_rdp_file_dropdown_open = false;
        virtualkeyboard_hide();
    }
    else if (field == FIELD_RDP_FILE)
    {
        refresh_rdp_file_list();
        g_rdp_file_focus_index = g_rdp_file_index;
        g_scale_dropdown_open = false;
        virtualkeyboard_hide();
    }
    else if (show_keyboard)
    {
        show_keyboard_for_field(field);
    }
    else
    {
        virtualkeyboard_hide();
    }

    main_debug_log_printf("form_edit_begin field=%d keyboard=%s",
                          (int)field, show_keyboard ? "show" : "hide");
}

static void move_scale_focus(int direction)
{
    size_t count = ARRAY_COUNT(g_scale_options);

    if (count == 0)
        return;

    if (direction > 0)
        g_scale_focus_index = (g_scale_focus_index + 1u) % count;
    else if (direction < 0)
        g_scale_focus_index = (g_scale_focus_index + count - 1u) % count;

    main_debug_log_printf("form_scale_focus index=%u value=%d direction=%d",
                          (unsigned int)g_scale_focus_index,
                          g_scale_options[g_scale_focus_index], direction);
}

static void move_rdp_file_focus(int direction)
{
    size_t count = rdp_file_option_count();

    if (count == 0)
        return;
    if (count > ARRAY_COUNT(g_rdp_file_option_rects))
        count = ARRAY_COUNT(g_rdp_file_option_rects);

    if (direction > 0)
        g_rdp_file_focus_index = (g_rdp_file_focus_index + 1u) % count;
    else if (direction < 0)
        g_rdp_file_focus_index = (g_rdp_file_focus_index + count - 1u) % count;

    main_debug_log_printf("rdp_file_focus index=%u direction=%d",
                          (unsigned int)g_rdp_file_focus_index, direction);
}

static void move_form_focus(int direction)
{
    int next;

    if (direction == 0)
        return;

    if (g_scale_dropdown_open)
    {
        move_scale_focus(-direction);
        return;
    }
    if (g_rdp_file_dropdown_open)
    {
        move_rdp_file_focus(-direction);
        return;
    }

    next = (int)g_form_focus + direction;
    if (next < 0)
        next = FORM_FOCUS_COUNT - 1;
    else if (next >= FORM_FOCUS_COUNT)
        next = 0;

    g_form_focus = (FormFocusTarget)next;
    g_form_editing = false;
    g_form_trackpad_y_accum = 0.0f;
    g_scale_dropdown_open = false;
    g_rdp_file_dropdown_open = false;
    virtualkeyboard_hide();
    ensure_form_focus_visible();

    main_debug_log_printf("form_focus_move focus=%d direction=%d",
                          (int)g_form_focus, direction);
}

static void enqueue_form_trackpad_navigation_step(int direction)
{
    if (direction == 0)
        return;

    direction = direction > 0 ? 1 : -1;
    if ((g_form_trackpad_pending_steps > 0 && direction < 0) ||
        (g_form_trackpad_pending_steps < 0 && direction > 0))
    {
        g_form_trackpad_pending_steps = 0;
        g_form_trackpad_next_nav_ms = 0;
    }

    if (g_form_trackpad_pending_steps > -FORM_TRACKPAD_NAV_QUEUE_MAX &&
        g_form_trackpad_pending_steps < FORM_TRACKPAD_NAV_QUEUE_MAX)
        g_form_trackpad_pending_steps += direction;

    main_debug_log_printf("form_trackpad_step_queued direction=%d pending=%d focus=%d",
                          direction, g_form_trackpad_pending_steps,
                          (int)g_form_focus);
}

static bool process_form_trackpad_navigation_queue(bool force)
{
    const uint64_t now_ms = monotonic_milliseconds();
    int direction;

    if (g_mode != APP_MODE_FORM || g_form_trackpad_pending_steps == 0)
        return false;

    if (!force && g_form_trackpad_next_nav_ms != 0 &&
        now_ms < g_form_trackpad_next_nav_ms)
    {
        return false;
    }

    direction = g_form_trackpad_pending_steps > 0 ? 1 : -1;
    g_form_trackpad_pending_steps -= direction;
    g_form_trackpad_y_accum = 0.0f;
    move_form_focus(direction);
    g_form_trackpad_next_nav_ms = now_ms + FORM_TRACKPAD_NAV_STEP_MS;
    g_form_trackpad_render_requested = true;

    main_debug_log_printf("form_trackpad_step_apply direction=%d pending=%d focus=%d",
                          direction, g_form_trackpad_pending_steps,
                          (int)g_form_focus);
    return true;
}

static void activate_form_focus(bool show_keyboard)
{
    if (g_scale_dropdown_open)
    {
        set_scale_field_value(g_scale_focus_index);
        g_scale_dropdown_open = false;
        begin_form_field_edit(FIELD_SCALE, false);
        main_debug_log_printf("form_scale_select index=%u value=%d",
                              (unsigned int)g_scale_index,
                              g_scale_options[g_scale_index]);
        return;
    }
    if (g_rdp_file_dropdown_open)
    {
        const size_t index = g_rdp_file_focus_index;

        g_rdp_file_dropdown_open = false;
        load_rdp_file_by_index(index);
        begin_form_field_edit(FIELD_RDP_FILE, false);
        main_debug_log_printf("rdp_file_select index=%u", (unsigned int)index);
        return;
    }

    if (form_focus_is_field(g_form_focus))
    {
        const FieldId field = form_focus_field(g_form_focus);

        if (field == FIELD_SCALE)
        {
            g_active_field = FIELD_SCALE;
            g_form_editing = true;
            g_scale_focus_index = g_scale_index;
            g_scale_dropdown_open = true;
            g_rdp_file_dropdown_open = false;
            virtualkeyboard_hide();
            main_debug_log_printf("form_scale_open index=%u value=%d",
                                  (unsigned int)g_scale_focus_index,
                                  g_scale_options[g_scale_focus_index]);
        }
        else if (field == FIELD_RDP_FILE)
        {
            refresh_rdp_file_list();
            g_active_field = FIELD_RDP_FILE;
            g_form_editing = true;
            g_rdp_file_focus_index = g_rdp_file_index;
            g_rdp_file_dropdown_open = true;
            g_scale_dropdown_open = false;
            virtualkeyboard_hide();
            if (g_rdp_file_count == 0)
                set_status("No .rdp files in misc/Free");
            main_debug_log_printf("rdp_file_open count=%u selected=%u",
                                  (unsigned int)g_rdp_file_count,
                                  (unsigned int)g_rdp_file_index);
        }
        else
        {
            begin_form_field_edit(field, show_keyboard);
        }
        return;
    }

    g_form_editing = false;
    reset_form_trackpad_navigation();
    g_scale_dropdown_open = false;
    g_rdp_file_dropdown_open = false;
    virtualkeyboard_hide();

    if (g_form_focus == FORM_FOCUS_CONNECT)
    {
        main_debug_log_printf("form_focus_activate connect");
        start_connection();
    }
    else if (g_form_focus == FORM_FOCUS_REMEMBER)
    {
        g_remember_profile = !g_remember_profile;
        set_status(g_remember_profile ? "Connection will be remembered" :
                                        "Connection will not be saved");
        main_debug_log_printf("form_focus_activate remember=%s",
                              g_remember_profile ? "true" : "false");
    }
}

static void append_char_to_field(InputField* field, int ch)
{
    size_t len;

    if (!field)
        return;

    if (field->numeric && !isdigit(ch))
        return;

    len = strlen(field->value);
    if (len + 1 >= sizeof(field->value))
        return;

    field->value[len] = (char)ch;
    field->value[len + 1] = '\0';
}

static void delete_char_from_field(InputField* field)
{
    size_t len;

    if (!field)
        return;

    len = strlen(field->value);
    if (len == 0)
        return;

    field->value[len - 1] = '\0';
}

static bool is_alt_key(int key_sym)
{
    return key_sym == KEYCODE_LEFT_ALT || key_sym == KEYCODE_RIGHT_ALT;
}

static bool is_shift_key(int key_sym)
{
    return key_sym == KEYCODE_LEFT_SHIFT || key_sym == KEYCODE_RIGHT_SHIFT;
}

static bool is_sym_key(int key_sym)
{
    return key_sym == BB10_KEYCODE_SYM;
}

static bool is_text_latch_key(int key_sym)
{
    return is_alt_key(key_sym) || is_shift_key(key_sym) || is_sym_key(key_sym);
}

static bool is_back_key_sym(int key_sym)
{
    return key_sym == KEYCODE_AC_BACK ||
           key_sym == KEYCODE_MENU_ESCAPE ||
           key_sym == KEYCODE_ESCAPE;
}

static bool is_backspace_key_sym(int key_sym)
{
    return key_sym == 8 || key_sym == 127 || key_sym == KEYCODE_BACKSPACE;
}

static bool is_sym_modifier_active(int key_modifiers)
{
    const int sym_modifiers = KEYMOD_ALTGR | KEYMOD_ALTGR_LOCK |
                              KEYMOD_SHL3 | KEYMOD_SHL3_LOCK |
                              KEYMOD_MOD6 | KEYMOD_MOD6_LOCK |
                              KEYMOD_MOD7 | KEYMOD_MOD7_LOCK |
                              KEYMOD_MOD8 | KEYMOD_MOD8_LOCK;

    return (key_modifiers & sym_modifiers) != 0;
}

static bool is_ascii_alpha_key(int key_sym)
{
    return (key_sym >= 'a' && key_sym <= 'z') ||
           (key_sym >= 'A' && key_sym <= 'Z');
}

static bool is_printable_codepoint(int key_sym)
{
    return key_sym >= 32 && key_sym < KEYCODE_PC_KEYS && key_sym <= 0xFFFF;
}

static int normalize_ascii_key_sym(int key_sym)
{
    if (key_sym >= 'A' && key_sym <= 'Z')
        return tolower(key_sym);
    return key_sym;
}

static bool bb10_default_alt_symbol(int key_sym, int* out_symbol)
{
    switch (normalize_ascii_key_sym(key_sym))
    {
        case 'q': *out_symbol = '#'; return true;
        case 'w': *out_symbol = '1'; return true;
        case 'e': *out_symbol = '2'; return true;
        case 'r': *out_symbol = '3'; return true;
        case 't': *out_symbol = '('; return true;
        case 'y': *out_symbol = ')'; return true;
        case 'u': *out_symbol = '_'; return true;
        case 'i': *out_symbol = '-'; return true;
        case 'o': *out_symbol = '+'; return true;
        case 'p': *out_symbol = '@'; return true;
        case 'a': *out_symbol = '*'; return true;
        case 's': *out_symbol = '4'; return true;
        case 'd': *out_symbol = '5'; return true;
        case 'f': *out_symbol = '6'; return true;
        case 'g': *out_symbol = '/'; return true;
        case 'h': *out_symbol = ':'; return true;
        case 'j': *out_symbol = ';'; return true;
        case 'k': *out_symbol = '\''; return true;
        case 'l': *out_symbol = '"'; return true;
        case 'z': *out_symbol = '7'; return true;
        case 'x': *out_symbol = '8'; return true;
        case 'c': *out_symbol = '9'; return true;
        case 'v': *out_symbol = '?'; return true;
        case 'b': *out_symbol = '!'; return true;
        case 'n': *out_symbol = ','; return true;
        case 'm': *out_symbol = '.'; return true;
        default:
            return false;
    }
}

static void remember_alternate_sym(int key_sym, int alternate_sym, bool has_alternate_sym)
{
    key_sym = normalize_ascii_key_sym(key_sym);
    if (key_sym < 0 || key_sym >= (int)ARRAY_COUNT(g_alt_symbol_cache))
        return;
    if (!has_alternate_sym || !is_printable_codepoint(alternate_sym) ||
        is_alt_key(key_sym) || alternate_sym == key_sym)
        return;

    g_alt_symbol_cache[key_sym] = alternate_sym;
}

static bool effective_alt_down(int key_modifiers);

static bool resolve_alternate_sym(int key_sym, int key_modifiers,
                                  int alternate_sym, bool has_alternate_sym,
                                  int* resolved_sym)
{
    int normalized_key = normalize_ascii_key_sym(key_sym);

    if (!effective_alt_down(key_modifiers) || is_alt_key(key_sym))
        return false;

    if (has_alternate_sym && is_printable_codepoint(alternate_sym) &&
        alternate_sym != key_sym)
    {
        *resolved_sym = alternate_sym;
        return true;
    }

    if (normalized_key >= 0 && normalized_key < (int)ARRAY_COUNT(g_alt_symbol_cache) &&
        g_alt_symbol_cache[normalized_key] != 0)
    {
        *resolved_sym = g_alt_symbol_cache[normalized_key];
        return true;
    }

    return bb10_default_alt_symbol(key_sym, resolved_sym);
}

static void clear_local_alt_state(void)
{
    g_local_left_alt_down = false;
    g_local_right_alt_down = false;
    g_local_alt_consumed = false;
    g_pending_alt_once = false;
}

static bool local_alt_down(void)
{
    return g_local_left_alt_down || g_local_right_alt_down;
}

static bool local_shift_down(void)
{
    return g_local_left_shift_down || g_local_right_shift_down;
}

static bool local_sym_down(void)
{
    return g_local_sym_down;
}

static bool effective_os_alt_modifier(int key_modifiers)
{
    const bool os_alt_active =
        ((key_modifiers & (KEYMOD_ALT | KEYMOD_ALTGR |
                           KEYMOD_ALT_LOCK | KEYMOD_ALTGR_LOCK)) != 0);

    if (!g_ignore_os_alt_modifier)
        return os_alt_active;

    if (!os_alt_active)
        g_ignore_os_alt_modifier = false;

    return false;
}

static bool effective_alt_down(int key_modifiers)
{
    return local_alt_down() || g_pending_alt_once || effective_os_alt_modifier(key_modifiers);
}

static bool effective_shift_down(int key_modifiers)
{
    return local_shift_down() || g_pending_shift_once ||
           ((key_modifiers & KEYMOD_SHIFT) != 0);
}

static bool effective_sym_down(int key_modifiers)
{
    return local_sym_down() || g_pending_sym_once ||
           is_sym_modifier_active(key_modifiers);
}

static void consume_alt_latch(void)
{
    if (local_alt_down())
        g_local_alt_consumed = true;
    g_pending_alt_once = false;
}

static void consume_shift_latch(void)
{
    if (local_shift_down())
        g_local_shift_consumed = true;
    g_pending_shift_once = false;
}

static void consume_sym_latch(void)
{
    if (local_sym_down())
        g_local_sym_consumed = true;
    g_pending_sym_once = false;
}

static void clear_text_latches(void)
{
    consume_alt_latch();
    consume_shift_latch();
    consume_sym_latch();
}

static void clear_pending_modifier_latches_except(char keep)
{
    if (keep != 'A' && keep != 'S')
        g_pending_alt_once = false;
    if (keep != '^')
        g_pending_shift_once = false;
    if (keep != 'S' && keep != 'A')
        g_pending_sym_once = false;
}

static void mark_modifier_indicator(char label)
{
    g_modifier_indicator_last = label;
    clear_pending_modifier_latches_except(label);
}

static void update_local_modifier_state(int key_sym, bool is_down, bool is_repeat)
{
    if (is_repeat)
        return;

    if (key_sym == KEYCODE_LEFT_ALT)
    {
        if (!is_down && g_local_left_alt_down && !g_local_alt_consumed)
        {
            g_pending_alt_once = true;
            g_modifier_indicator_last = 'A';
        }
        g_local_left_alt_down = is_down;
        if (is_down)
        {
            mark_modifier_indicator('A');
            g_ignore_os_alt_modifier = false;
            g_local_alt_consumed = false;
            g_pending_alt_once = false;
        }
    }
    else if (key_sym == KEYCODE_RIGHT_ALT)
    {
        if (!is_down && g_local_right_alt_down && !g_local_alt_consumed)
        {
            g_pending_alt_once = true;
            g_modifier_indicator_last = 'A';
        }
        g_local_right_alt_down = is_down;
        if (is_down)
        {
            mark_modifier_indicator('A');
            g_ignore_os_alt_modifier = false;
            g_local_alt_consumed = false;
            g_pending_alt_once = false;
        }
    }
    else if (key_sym == KEYCODE_LEFT_SHIFT)
    {
        if (!is_down && g_local_left_shift_down && !g_local_shift_consumed)
        {
            g_pending_shift_once = true;
            g_modifier_indicator_last = '^';
        }
        g_local_left_shift_down = is_down;
        if (is_down)
        {
            mark_modifier_indicator('^');
            g_local_shift_consumed = false;
            g_pending_shift_once = false;
        }
    }
    else if (key_sym == KEYCODE_RIGHT_SHIFT)
    {
        if (!is_down && g_local_right_shift_down && !g_local_shift_consumed)
        {
            g_pending_shift_once = true;
            g_modifier_indicator_last = '^';
        }
        g_local_right_shift_down = is_down;
        if (is_down)
        {
            mark_modifier_indicator('^');
            g_local_shift_consumed = false;
            g_pending_shift_once = false;
        }
    }
    else if (is_sym_key(key_sym))
    {
        if (!is_down && g_local_sym_down && g_touch_sym_drag_active)
            finish_touch_sym_drag("sym_up");
        if (!is_down && g_local_sym_down && g_screen_pointer_sym_drag_active)
            finish_screen_pointer_sym_drag("sym_up");
        if (!is_down && g_local_sym_down && !g_local_sym_consumed)
        {
            g_pending_sym_once = true;
            g_modifier_indicator_last = 'S';
        }
        g_local_sym_down = is_down;
        if (is_down)
        {
            mark_modifier_indicator('S');
            g_local_sym_consumed = false;
            g_pending_sym_once = false;
        }
    }
}

static void handle_form_key(int key_sym, int text_sym, bool has_text_sym)
{
    int input_sym = has_text_sym ? text_sym : key_sym;

    if (g_scale_dropdown_open || g_rdp_file_dropdown_open)
    {
        if (key_sym == KEYCODE_UP || key_sym == KEYCODE_LEFT)
        {
            clear_text_latches();
            if (g_scale_dropdown_open)
                move_scale_focus(-1);
            else
                move_rdp_file_focus(-1);
            return;
        }

        if (key_sym == KEYCODE_DOWN || key_sym == KEYCODE_RIGHT ||
            key_sym == '\t' || key_sym == KEYCODE_TAB)
        {
            clear_text_latches();
            if (g_scale_dropdown_open)
                move_scale_focus(1);
            else
                move_rdp_file_focus(1);
            return;
        }

        if (key_sym == '\r' || key_sym == '\n' || key_sym == KEYCODE_RETURN ||
            key_sym == ' ')
        {
            clear_text_latches();
            activate_form_focus(false);
            return;
        }

        if (key_sym == KEYCODE_ESCAPE)
        {
            clear_text_latches();
            g_scale_dropdown_open = false;
            g_rdp_file_dropdown_open = false;
            return;
        }

        clear_text_latches();
        return;
    }

    if (!g_form_editing)
    {
        if (key_sym == KEYCODE_UP || key_sym == KEYCODE_LEFT)
        {
            clear_text_latches();
            move_form_focus(-1);
            return;
        }

        if (key_sym == KEYCODE_DOWN || key_sym == KEYCODE_RIGHT ||
            key_sym == '\t' || key_sym == KEYCODE_TAB)
        {
            clear_text_latches();
            move_form_focus(1);
            return;
        }

        if (key_sym == '\r' || key_sym == '\n' || key_sym == KEYCODE_RETURN ||
            key_sym == ' ')
        {
            clear_text_latches();
            activate_form_focus(false);
            return;
        }

        clear_text_latches();
        return;
    }

    if (key_sym == '\r' || key_sym == '\n' || key_sym == KEYCODE_RETURN)
    {
        clear_text_latches();
        if (g_active_field == FIELD_SCALE || g_active_field == FIELD_RDP_FILE)
        {
            if (g_active_field == FIELD_RDP_FILE)
                start_connection();
            else
            {
                g_active_field = FIELD_RDP_FILE;
                g_form_focus = form_focus_from_field(g_active_field);
                ensure_form_focus_visible();
                show_keyboard_for_field(g_active_field);
            }
        }
        else
        {
            g_active_field = (FieldId)((int)g_active_field + 1);
            g_form_focus = form_focus_from_field(g_active_field);
            ensure_form_focus_visible();
            show_keyboard_for_field(g_active_field);
        }
        return;
    }

    if (key_sym == '\t' || key_sym == KEYCODE_TAB)
    {
        clear_text_latches();
        g_active_field = (FieldId)(((int)g_active_field + 1) % FIELD_COUNT);
        g_form_focus = form_focus_from_field(g_active_field);
        ensure_form_focus_visible();
        show_keyboard_for_field(g_active_field);
        return;
    }

    if (g_active_field == FIELD_SCALE)
    {
        if (key_sym == KEYCODE_LEFT || key_sym == KEYCODE_UP)
        {
            clear_text_latches();
            if (g_scale_index == 0)
                set_scale_field_value(ARRAY_COUNT(g_scale_options) - 1u);
            else
                set_scale_field_value(g_scale_index - 1u);
        }
        else if (key_sym == KEYCODE_RIGHT || key_sym == KEYCODE_DOWN || key_sym == ' ')
        {
            clear_text_latches();
            cycle_scale_field();
        }
        return;
    }
    if (g_active_field == FIELD_RDP_FILE)
    {
        if (key_sym == KEYCODE_LEFT || key_sym == KEYCODE_UP)
        {
            clear_text_latches();
            refresh_rdp_file_list();
            if (g_rdp_file_index == 0)
                load_rdp_file_by_index(rdp_file_option_count() - 1u);
            else
                load_rdp_file_by_index(g_rdp_file_index - 1u);
        }
        else if (key_sym == KEYCODE_RIGHT || key_sym == KEYCODE_DOWN || key_sym == ' ')
        {
            clear_text_latches();
            refresh_rdp_file_list();
            load_rdp_file_by_index((g_rdp_file_index + 1u) % rdp_file_option_count());
        }
        return;
    }

    if (key_sym == 8 || key_sym == 127 || key_sym == KEYCODE_BACKSPACE ||
        key_sym == KEYCODE_DELETE)
    {
        clear_text_latches();
        delete_char_from_field(&g_fields[g_active_field]);
        return;
    }

    if (has_text_sym)
    {
        consume_alt_latch();
        consume_shift_latch();
    }

    if (!has_text_sym && effective_shift_down(0) && input_sym >= 'a' && input_sym <= 'z')
        input_sym = toupper(input_sym);

    if (!has_text_sym && effective_shift_down(0) &&
        ((input_sym >= 'a' && input_sym <= 'z') || (input_sym >= 'A' && input_sym <= 'Z')))
    {
        consume_shift_latch();
    }

    if (input_sym >= 32 && input_sym <= 126)
    {
        if (!has_text_sym)
            g_pending_alt_once = false;
        consume_sym_latch();
        if (!(input_sym >= 'A' && input_sym <= 'Z'))
            g_pending_shift_once = false;
        append_char_to_field(&g_fields[g_active_field], input_sym);
    }
    else
    {
        clear_text_latches();
    }
}

static void show_keyboard_for_field(FieldId field)
{
    virtualkeyboard_layout_t layout = VIRTUALKEYBOARD_LAYOUT_DEFAULT;
    virtualkeyboard_enter_t enter = VIRTUALKEYBOARD_ENTER_NEXT;
    const InputField* input = &g_fields[field];

    g_scale_dropdown_open = false;
    g_rdp_file_dropdown_open = false;

    if (field == FIELD_SCALE || field == FIELD_RDP_FILE)
    {
        virtualkeyboard_hide();
        return;
    }

    if (input->secret)
        layout = VIRTUALKEYBOARD_LAYOUT_PASSWORD;
    else if (input->numeric)
        layout = VIRTUALKEYBOARD_LAYOUT_NUMBER;
    else if (field == FIELD_HOST)
        layout = VIRTUALKEYBOARD_LAYOUT_URL;

    virtualkeyboard_change_options(layout, enter);
    virtualkeyboard_show();
}

static bool map_key_sym_to_rdp_scancode(int key_sym, unsigned int* scancode,
                                        bool* extended, bool* modifier)
{
    if (!scancode || !extended || !modifier)
        return false;

    *extended = false;
    *modifier = false;

    switch (key_sym)
    {
        case '\r':
        case '\n':
        case KEYCODE_RETURN:
            *scancode = RDP_KEY_SCANCODE_RETURN;
            return true;
        case '\t':
        case KEYCODE_TAB:
            *scancode = RDP_KEY_SCANCODE_TAB;
            return true;
        case 8:
        case 127:
        case KEYCODE_BACKSPACE:
            *scancode = RDP_KEY_SCANCODE_BACKSPACE;
            return true;
        case KEYCODE_ESCAPE:
            *scancode = RDP_KEY_SCANCODE_ESCAPE;
            return true;
        case KEYCODE_INSERT:
            *scancode = RDP_KEY_SCANCODE_INSERT;
            *extended = true;
            return true;
        case KEYCODE_DELETE:
            *scancode = RDP_KEY_SCANCODE_DELETE;
            *extended = true;
            return true;
        case KEYCODE_HOME:
            *scancode = RDP_KEY_SCANCODE_HOME;
            *extended = true;
            return true;
        case KEYCODE_END:
            *scancode = RDP_KEY_SCANCODE_END;
            *extended = true;
            return true;
        case KEYCODE_PG_UP:
            *scancode = RDP_KEY_SCANCODE_PAGE_UP;
            *extended = true;
            return true;
        case KEYCODE_PG_DOWN:
            *scancode = RDP_KEY_SCANCODE_PAGE_DOWN;
            *extended = true;
            return true;
        case KEYCODE_LEFT:
            *scancode = RDP_KEY_SCANCODE_ARROW_LEFT;
            *extended = true;
            return true;
        case KEYCODE_RIGHT:
            *scancode = RDP_KEY_SCANCODE_ARROW_RIGHT;
            *extended = true;
            return true;
        case KEYCODE_UP:
            *scancode = RDP_KEY_SCANCODE_ARROW_UP;
            *extended = true;
            return true;
        case KEYCODE_DOWN:
            *scancode = RDP_KEY_SCANCODE_ARROW_DOWN;
            *extended = true;
            return true;
        case KEYCODE_LEFT_SHIFT:
            *scancode = RDP_KEY_SCANCODE_LEFT_SHIFT;
            *modifier = true;
            return true;
        case KEYCODE_RIGHT_SHIFT:
            *scancode = RDP_KEY_SCANCODE_RIGHT_SHIFT;
            *modifier = true;
            return true;
        case KEYCODE_LEFT_CTRL:
            *scancode = RDP_KEY_SCANCODE_CTRL;
            *modifier = true;
            return true;
        case KEYCODE_RIGHT_CTRL:
            *scancode = RDP_KEY_SCANCODE_CTRL;
            *extended = true;
            *modifier = true;
            return true;
        case KEYCODE_LEFT_ALT:
            *scancode = RDP_KEY_SCANCODE_ALT;
            *modifier = true;
            return true;
        case KEYCODE_RIGHT_ALT:
            *scancode = RDP_KEY_SCANCODE_ALT;
            *extended = true;
            *modifier = true;
            return true;
        default:
            break;
    }

    if (key_sym >= KEYCODE_F1 && key_sym <= KEYCODE_F12)
    {
        *scancode = 0x3Bu + (unsigned int)(key_sym - KEYCODE_F1);
        return true;
    }

    return false;
}

static bool is_return_key(int key_sym)
{
    return key_sym == '\r' || key_sym == '\n' || key_sym == KEYCODE_RETURN;
}

static bool remote_shift_down(void)
{
    return g_remote_left_shift_down || g_remote_right_shift_down;
}

static bool ascii_key_to_scancode(int key_sym, unsigned int* scancode, bool* shift);

static bool send_connected_modifier_event(int key_sym, unsigned int scancode,
                                          bool extended, bool is_down)
{
    bool* state = NULL;

    if (key_sym == KEYCODE_LEFT_ALT)
        state = &g_remote_left_alt_down;
    else if (key_sym == KEYCODE_RIGHT_ALT)
        state = &g_remote_right_alt_down;
    else if (key_sym == KEYCODE_LEFT_SHIFT)
        state = &g_remote_left_shift_down;
    else if (key_sym == KEYCODE_RIGHT_SHIFT)
        state = &g_remote_right_shift_down;

    if (state && *state == is_down)
        return true;

    if (!rdp_client_send_scancode_event(g_rdp, scancode, extended, is_down))
    {
        set_status("Input queue busy");
        return false;
    }

    if (state)
        *state = is_down;

    return true;
}

static bool release_remote_alt_keys(void)
{
    if (g_remote_left_alt_down)
    {
        if (!rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_ALT, false, false))
        {
            set_status("Input queue busy");
            return false;
        }
        g_remote_left_alt_down = false;
    }

    if (g_remote_right_alt_down)
    {
        if (!rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_ALT, true, false))
        {
            set_status("Input queue busy");
            return false;
        }
        g_remote_right_alt_down = false;
    }

    g_remote_alt_tab_hold = false;
    return true;
}

static bool release_remote_alt_tab_hold(void)
{
    if (!g_remote_alt_tab_hold)
        return true;

    main_debug_log_printf("remote_alt_tab_hold_release");
    return release_remote_alt_keys();
}

static bool release_remote_shift_keys(bool force)
{
    if (force || g_remote_left_shift_down)
    {
        if (!rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT,
                                            false, false))
        {
            set_status("Input queue busy");
            return false;
        }
        g_remote_left_shift_down = false;
    }

    if (force || g_remote_right_shift_down)
    {
        if (!rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_RIGHT_SHIFT,
                                            false, false))
        {
            set_status("Input queue busy");
            return false;
        }
        g_remote_right_shift_down = false;
    }

    return true;
}

static bool send_ctrl_ascii_shortcut(int key_sym)
{
    unsigned int scancode = 0;
    bool shift = false;
    bool ok = true;

    key_sym = normalize_ascii_key_sym(key_sym);
    if (!ascii_key_to_scancode(key_sym, &scancode, &shift) || shift)
        return false;

    ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_CTRL, false, true);
    if (ok)
        ok = rdp_client_send_scancode(g_rdp, scancode, false);
    ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_CTRL, false, false) && ok;

    if (!ok)
    {
        set_status("Input queue busy");
        return false;
    }

    return true;
}

static bool send_escape_key(void)
{
    if (!rdp_client_send_scancode(g_rdp, RDP_KEY_SCANCODE_ESCAPE, false))
    {
        set_status("Input queue busy");
        return false;
    }

    return true;
}

static bool send_alt_tab_hold(void)
{
    bool ok = true;

    if (!g_remote_left_alt_down && !g_remote_right_alt_down)
    {
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_ALT,
                                            false, true);
        if (ok)
            g_remote_left_alt_down = true;
    }

    if (ok)
        ok = rdp_client_send_scancode(g_rdp, RDP_KEY_SCANCODE_TAB, false);

    if (!ok)
    {
        set_status("Input queue busy");
        return false;
    }

    g_remote_alt_tab_hold = true;
    return true;
}

static bool send_remote_hangul_toggle(void)
{
    if (!release_remote_alt_keys())
        return false;

    if (!rdp_client_send_scancode(g_rdp, RDP_KEY_SCANCODE_HANGUL, false))
    {
        set_status("Input queue busy");
        return false;
    }

    g_remote_hangul_mode = !g_remote_hangul_mode;
    clear_local_alt_state();
    g_ignore_os_alt_modifier = true;
    main_debug_log_printf("hangul_toggle remote_hangul_mode=%s ignore_os_alt=true",
                          g_remote_hangul_mode ? "true" : "false");
    set_status(g_remote_hangul_mode ? "Korean input" : "English input");
    return true;
}

static bool send_shifted_return(void)
{
    const bool synthetic_shift = !remote_shift_down();
    bool ok = true;

    if (synthetic_shift)
    {
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT,
                                            false, true);
        if (ok)
            g_remote_left_shift_down = true;
    }

    if (ok)
        ok = rdp_client_send_scancode(g_rdp, RDP_KEY_SCANCODE_RETURN, false);

    if (synthetic_shift)
    {
        const bool release_ok =
            rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT,
                                           false, false);
        if (release_ok)
            g_remote_left_shift_down = false;
        ok = release_ok && ok;
    }

    if (!ok)
    {
        set_status("Input queue busy");
        return false;
    }

    return true;
}

static bool ascii_key_to_scancode(int key_sym, unsigned int* scancode, bool* shift)
{
    if (!scancode || !shift)
        return false;

    *shift = false;

    if (key_sym >= 'A' && key_sym <= 'Z')
    {
        *shift = true;
        key_sym = tolower(key_sym);
    }

    if (key_sym >= 'a' && key_sym <= 'z')
    {
        static const unsigned int letter_scancodes[26] = {
            0x1Eu, 0x30u, 0x2Eu, 0x20u, 0x12u, 0x21u, 0x22u, 0x23u, 0x17u,
            0x24u, 0x25u, 0x26u, 0x32u, 0x31u, 0x18u, 0x19u, 0x10u, 0x13u,
            0x1Fu, 0x14u, 0x16u, 0x2Fu, 0x11u, 0x2Du, 0x15u, 0x2Cu
        };
        *scancode = letter_scancodes[key_sym - 'a'];
        return true;
    }

    switch (key_sym)
    {
        case '1': *scancode = 0x02u; return true;
        case '2': *scancode = 0x03u; return true;
        case '3': *scancode = 0x04u; return true;
        case '4': *scancode = 0x05u; return true;
        case '5': *scancode = 0x06u; return true;
        case '6': *scancode = 0x07u; return true;
        case '7': *scancode = 0x08u; return true;
        case '8': *scancode = 0x09u; return true;
        case '9': *scancode = 0x0Au; return true;
        case '0': *scancode = 0x0Bu; return true;
        case '!': *scancode = 0x02u; *shift = true; return true;
        case '@': *scancode = 0x03u; *shift = true; return true;
        case '#': *scancode = 0x04u; *shift = true; return true;
        case '$': *scancode = 0x05u; *shift = true; return true;
        case '%': *scancode = 0x06u; *shift = true; return true;
        case '^': *scancode = 0x07u; *shift = true; return true;
        case '&': *scancode = 0x08u; *shift = true; return true;
        case '*': *scancode = 0x09u; *shift = true; return true;
        case '(': *scancode = 0x0Au; *shift = true; return true;
        case ')': *scancode = 0x0Bu; *shift = true; return true;
        case ' ': *scancode = 0x39u; return true;
        case '-': *scancode = 0x0Cu; return true;
        case '_': *scancode = 0x0Cu; *shift = true; return true;
        case '=': *scancode = 0x0Du; return true;
        case '+': *scancode = 0x0Du; *shift = true; return true;
        case '[': *scancode = 0x1Au; return true;
        case '{': *scancode = 0x1Au; *shift = true; return true;
        case ']': *scancode = 0x1Bu; return true;
        case '}': *scancode = 0x1Bu; *shift = true; return true;
        case '\\': *scancode = 0x2Bu; return true;
        case '|': *scancode = 0x2Bu; *shift = true; return true;
        case ';': *scancode = 0x27u; return true;
        case ':': *scancode = 0x27u; *shift = true; return true;
        case '\'': *scancode = 0x28u; return true;
        case '"': *scancode = 0x28u; *shift = true; return true;
        case '`': *scancode = 0x29u; return true;
        case '~': *scancode = 0x29u; *shift = true; return true;
        case ',': *scancode = 0x33u; return true;
        case '<': *scancode = 0x33u; *shift = true; return true;
        case '.': *scancode = 0x34u; return true;
        case '>': *scancode = 0x34u; *shift = true; return true;
        case '/': *scancode = 0x35u; return true;
        case '?': *scancode = 0x35u; *shift = true; return true;
        default:
            return false;
    }
}

static bool send_ascii_as_remote_key(int key_sym)
{
    unsigned int scancode = 0;
    bool shift = false;
    bool synthetic_shift = false;
    bool ok = true;

    if (!ascii_key_to_scancode(key_sym, &scancode, &shift))
        return false;

    if (!shift && !release_remote_shift_keys(true))
        return false;

    synthetic_shift = shift && !remote_shift_down();
    if (synthetic_shift)
    {
        ok = rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT, false, true);
        if (ok)
            g_remote_left_shift_down = true;
    }

    if (ok)
        ok = rdp_client_send_scancode(g_rdp, scancode, false);

    if (synthetic_shift)
    {
        const bool release_ok =
            rdp_client_send_scancode_event(g_rdp, RDP_KEY_SCANCODE_LEFT_SHIFT,
                                           false, false);
        if (release_ok)
            g_remote_left_shift_down = false;
        ok = release_ok && ok;
    }

    if (!ok)
        set_status("Input queue busy");

    return ok;
}

static bool handle_sym_connected_shortcut(int key_sym, int key_modifiers,
                                          bool is_down, bool is_repeat)
{
    const int normalized_key = normalize_ascii_key_sym(key_sym);
    const bool alt_active = effective_alt_down(key_modifiers) ||
                            g_remote_left_alt_down ||
                            g_remote_right_alt_down;
    bool handled = false;
    bool ok = false;

    if (!is_down || is_repeat || !effective_sym_down(key_modifiers))
        return false;

    if (alt_active && normalized_key == 't')
    {
        ok = send_alt_tab_hold();
        handled = true;
        if (ok)
        {
            main_debug_log_printf("input_route sym_alt_tab_hold sym=0x%08x",
                                  key_sym);
            consume_sym_latch();
            consume_alt_latch();
            g_modifier_indicator_last = 'A';
        }
    }
    else if (normalized_key == 'c' || normalized_key == 'v' ||
             normalized_key == 'x')
    {
        if (!release_remote_alt_tab_hold())
            return true;

        ok = send_ctrl_ascii_shortcut(normalized_key);
        handled = true;
        if (ok)
        {
            main_debug_log_printf("input_route sym_ctrl_shortcut key=%c",
                                  normalized_key);
            clear_text_latches();
        }
    }
    else if (normalized_key == 'e')
    {
        if (!release_remote_alt_tab_hold())
            return true;

        ok = send_escape_key();
        handled = true;
        if (ok)
        {
            main_debug_log_printf("input_route sym_escape");
            clear_text_latches();
        }
    }

    return handled;
}

static void handle_connected_key(int key_sym, int key_flags, int key_modifiers,
                                 int alternate_sym, bool has_alternate_sym)
{
    unsigned int code = 0;
    unsigned int scancode = 0;
    bool extended = false;
    bool modifier = false;
    int resolved_alternate_sym = 0;
    const bool is_down = (key_flags & SCREEN_FLAG_KEY_DOWN) != 0;
    const bool is_repeat = (key_flags & SCREEN_FLAG_KEY_REPEAT) != 0;
    bool alt_modified = false;
    bool use_alternate = false;

    if (!g_rdp)
        return;

    if (is_text_latch_key(key_sym))
    {
        main_debug_log_printf("input_route local_text_latch_key sym=0x%08x flags=0x%08x pending_alt=%s pending_shift=%s pending_sym=%s",
                              key_sym, key_flags,
                              g_pending_alt_once ? "true" : "false",
                              g_pending_shift_once ? "true" : "false",
                              g_pending_sym_once ? "true" : "false");
        return;
    }

    if (handle_sym_connected_shortcut(key_sym, key_modifiers, is_down, is_repeat))
        return;

    if (g_remote_alt_tab_hold && is_down)
    {
        if (is_repeat)
        {
            main_debug_log_printf("input_route alt_tab_hold_repeat_swallow sym=0x%08x",
                                  key_sym);
            return;
        }

        main_debug_log_printf("input_route alt_tab_hold_cancel sym=0x%08x",
                              key_sym);
        if (!release_remote_alt_tab_hold())
            return;
        clear_text_latches();
        return;
    }

    alt_modified = effective_alt_down(key_modifiers) ||
                   g_remote_left_alt_down ||
                   g_remote_right_alt_down;
    use_alternate = resolve_alternate_sym(key_sym, key_modifiers,
                                          alternate_sym,
                                          has_alternate_sym,
                                          &resolved_alternate_sym);

    if (is_down && !is_repeat && is_return_key(key_sym) && alt_modified)
    {
        main_debug_log_printf("input_route hangul_toggle sym=0x%08x modifiers=0x%08x",
                              key_sym, key_modifiers);
        consume_alt_latch();
        consume_shift_latch();
        consume_sym_latch();
        send_remote_hangul_toggle();
        return;
    }

    if ((is_down || is_repeat) && is_return_key(key_sym) &&
        effective_shift_down(key_modifiers))
    {
        main_debug_log_printf("input_route shifted_return sym=0x%08x modifiers=0x%08x",
                              key_sym, key_modifiers);
        if (send_shifted_return())
            clear_text_latches();
        return;
    }

    if ((is_down || is_repeat) && use_alternate)
    {
        bool alternate_shift = false;

        if (!release_remote_alt_keys())
            return;

        if (ascii_key_to_scancode(resolved_alternate_sym, &scancode,
                                  &alternate_shift))
        {
            if (send_ascii_as_remote_key(resolved_alternate_sym))
            {
                main_debug_log_printf("input_route alternate_scancode sym=0x%08x alt=0x%08x",
                                      key_sym, resolved_alternate_sym);
                consume_alt_latch();
                consume_shift_latch();
                consume_sym_latch();
            }
            return;
        }

        main_debug_log_printf("input_route alternate_unicode sym=0x%08x alt=0x%08x",
                              key_sym, resolved_alternate_sym);
        if (rdp_client_send_unicode(g_rdp, (unsigned int)resolved_alternate_sym))
        {
            consume_alt_latch();
            consume_shift_latch();
            consume_sym_latch();
        }
        else
        {
            set_status("Input queue busy");
        }
        return;
    }

    if ((is_down || is_repeat) && is_ascii_alpha_key(key_sym))
    {
        const bool shifted = effective_shift_down(key_modifiers);
        const int base_sym = normalize_ascii_key_sym(key_sym);
        const int send_sym = shifted ? toupper(base_sym) : base_sym;

        if (send_ascii_as_remote_key(send_sym))
        {
            main_debug_log_printf("input_route ascii_scancode sym=0x%08x send=0x%08x flags=0x%08x hangul=%s shifted=%s",
                                  key_sym, send_sym, key_flags,
                                  g_remote_hangul_mode ? "true" : "false",
                                  shifted ? "true" : "false");
            consume_alt_latch();
            consume_sym_latch();
            if (shifted)
                consume_shift_latch();
            else
                g_pending_shift_once = false;
            return;
        }
        return;
    }

    if (map_key_sym_to_rdp_scancode(key_sym, &scancode, &extended, &modifier))
    {
        clear_text_latches();
        if (modifier)
        {
            if (!is_repeat)
                send_connected_modifier_event(key_sym, scancode, extended, is_down);
        }
        else if (is_down || is_repeat)
        {
            main_debug_log_printf("input_route mapped_scancode sym=0x%08x scancode=0x%02x extended=%s",
                                  key_sym, scancode, extended ? "true" : "false");
            if (!rdp_client_send_scancode(g_rdp, scancode, extended))
                set_status("Input queue busy");
        }
        return;
    }

    if (is_down || is_repeat)
    {
        bool ascii_shift = false;

        if (ascii_key_to_scancode(key_sym, &scancode, &ascii_shift))
        {
            if (send_ascii_as_remote_key(key_sym))
            {
                main_debug_log_printf("input_route printable_scancode sym=0x%08x flags=0x%08x hangul=%s",
                                      key_sym, key_flags,
                                      g_remote_hangul_mode ? "true" : "false");
                clear_text_latches();
            }
            return;
        }
    }

    if ((is_down || is_repeat) && is_printable_codepoint(key_sym))
        code = (unsigned int)key_sym;

    if (code != 0)
    {
        main_debug_log_printf("input_route unicode sym=0x%08x code=0x%04x flags=0x%08x",
                              key_sym, code, key_flags);
        if (rdp_client_send_unicode(g_rdp, code))
            clear_text_latches();
        else
            set_status("Input queue busy");
    }
    else if (is_down || is_repeat)
    {
        main_debug_log_printf("input_route unhandled_clear_latch sym=0x%08x flags=0x%08x",
                              key_sym, key_flags);
        clear_text_latches();
    }
}

static void handle_key_event(screen_event_t screen_event)
{
    int key_sym = 0;
    int alternate_sym = 0;
    int key_flags = 0;
    int key_modifiers = 0;
    int resolved_alternate_sym = 0;
    bool has_alternate_sym = false;
    bool use_alternate_sym = false;
    bool key_down = false;
    bool key_repeat = false;

    if (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_KEY_FLAGS, &key_flags) != 0)
        return;
    if ((key_flags & SCREEN_FLAG_SYM_VALID) == 0)
        return;
    if (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_KEY_SYM, &key_sym) != 0)
        return;
    screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_KEY_MODIFIERS, &key_modifiers);
    has_alternate_sym =
        (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_KEY_ALTERNATE_SYM,
                                      &alternate_sym) == 0);

    key_down = (key_flags & SCREEN_FLAG_KEY_DOWN) != 0;
    key_repeat = (key_flags & SCREEN_FLAG_KEY_REPEAT) != 0;
    remember_alternate_sym(key_sym, alternate_sym, has_alternate_sym);
    update_local_modifier_state(key_sym, key_down, key_repeat);
    use_alternate_sym = resolve_alternate_sym(key_sym, key_modifiers,
                                              alternate_sym, has_alternate_sym,
                                              &resolved_alternate_sym);

    main_debug_log_printf("screen_key mode=%d flags=0x%08x sym=0x%08x alt=0x%08x alt_resolved=0x%08x has_alt=%s modifiers=0x%08x local_alt=%s local_shift=%s local_sym=%s pending_alt=%s pending_shift=%s pending_sym=%s ignore_os_alt=%s hangul=%s use_alt=%s",
                          (int)g_mode, key_flags, key_sym, alternate_sym,
                          resolved_alternate_sym,
                          has_alternate_sym ? "true" : "false", key_modifiers,
                          local_alt_down() ? "true" : "false",
                          local_shift_down() ? "true" : "false",
                          local_sym_down() ? "true" : "false",
                          g_pending_alt_once ? "true" : "false",
                          g_pending_shift_once ? "true" : "false",
                          g_pending_sym_once ? "true" : "false",
                          g_ignore_os_alt_modifier ? "true" : "false",
                          g_remote_hangul_mode ? "true" : "false",
                          use_alternate_sym ? "true" : "false");

    if (is_text_latch_key(key_sym))
    {
        if (g_mode == APP_MODE_RDP && g_remote_alt_tab_hold && !key_down &&
            is_alt_key(key_sym))
        {
            main_debug_log_printf("alt_tab_hold_alt_key_up_release sym=0x%08x",
                                  key_sym);
            release_remote_alt_tab_hold();
            clear_text_latches();
            return;
        }

        main_debug_log_printf("local_text_latch_key sym=0x%08x flags=0x%08x pending_alt=%s pending_shift=%s pending_sym=%s",
                              key_sym, key_flags,
                              g_pending_alt_once ? "true" : "false",
                              g_pending_shift_once ? "true" : "false",
                              g_pending_sym_once ? "true" : "false");
        return;
    }

    if (key_down && !key_repeat &&
        is_backspace_key_sym(key_sym) && effective_sym_down(key_modifiers))
    {
        main_debug_log_printf("sym_backspace_key sym=0x%08x modifiers=0x%08x mode=%d local_sym=%s pending_sym=%s",
                              key_sym, key_modifiers, (int)g_mode,
                              local_sym_down() ? "true" : "false",
                              g_pending_sym_once ? "true" : "false");
        clear_text_latches();
        handle_navigator_back();
        return;
    }

    if (key_down && !key_repeat && is_back_key_sym(key_sym))
    {
        main_debug_log_printf("back_key sym=0x%08x modifiers=0x%08x mode=%d",
                              key_sym, key_modifiers, (int)g_mode);
        handle_navigator_back();
        return;
    }

    if (g_mode == APP_MODE_FORM)
    {
        if ((key_flags & (SCREEN_FLAG_KEY_DOWN | SCREEN_FLAG_KEY_REPEAT)) == 0)
            return;
        handle_form_key(key_sym, resolved_alternate_sym, use_alternate_sym);
    }
    else if (g_mode == APP_MODE_RDP)
    {
        handle_connected_key(key_sym, key_flags, key_modifiers,
                             alternate_sym, has_alternate_sym);
    }
}

static bool screen_event_position(screen_event_t screen_event, float* out_x, float* out_y)
{
    int position[2] = { 0, 0 };

    if (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_POSITION, position) != 0)
        return false;

    *out_x = (float)position[0];
    *out_y = (float)g_surface_height - (float)position[1];
    return true;
}

static int screen_event_touch_id(screen_event_t screen_event)
{
    int touch_id = 0;

    if (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_TOUCH_ID,
                                     &touch_id) != 0)
        return 0;

    return touch_id;
}

static void handle_form_touch(float x, float y)
{
    size_t i;

    layout_form();

    if (g_scale_dropdown_open)
    {
        layout_scale_dropdown();
        for (i = 0; i < ARRAY_COUNT(g_scale_options); i++)
        {
            if (point_in_rect(x, y, g_scale_option_rects[i]))
            {
                set_scale_field_value(i);
                begin_form_field_edit(FIELD_SCALE, false);
                g_scale_dropdown_open = false;
                virtualkeyboard_hide();
                return;
            }
        }

        g_scale_dropdown_open = false;
        return;
    }
    if (g_rdp_file_dropdown_open)
    {
        const size_t count = rdp_file_option_count();

        layout_rdp_file_dropdown();
        for (i = 0; i < count && i < ARRAY_COUNT(g_rdp_file_option_rects); i++)
        {
            if (point_in_rect(x, y, g_rdp_file_option_rects[i]))
            {
                g_rdp_file_focus_index = i;
                load_rdp_file_by_index(i);
                begin_form_field_edit(FIELD_RDP_FILE, false);
                g_rdp_file_dropdown_open = false;
                virtualkeyboard_hide();
                return;
            }
        }

        g_rdp_file_dropdown_open = false;
        return;
    }

    for (i = 0; i < FIELD_COUNT; i++)
    {
        if (point_in_rect(x, y, g_field_rects[i]))
        {
            const FieldId field = (FieldId)i;
            g_form_focus = form_focus_from_field(field);
            ensure_form_focus_visible();
            if (field == FIELD_SCALE)
            {
                g_active_field = FIELD_SCALE;
                g_form_editing = true;
                g_scale_focus_index = g_scale_index;
                g_scale_dropdown_open = !g_scale_dropdown_open;
                g_rdp_file_dropdown_open = false;
                virtualkeyboard_hide();
            }
            else if (field == FIELD_RDP_FILE)
            {
                refresh_rdp_file_list();
                g_active_field = FIELD_RDP_FILE;
                g_form_editing = true;
                g_rdp_file_focus_index = g_rdp_file_index;
                g_rdp_file_dropdown_open = !g_rdp_file_dropdown_open;
                g_scale_dropdown_open = false;
                if (g_rdp_file_count == 0)
                    set_status("No .rdp files in misc/Free");
                virtualkeyboard_hide();
            }
            else
            {
                g_scale_dropdown_open = false;
                g_rdp_file_dropdown_open = false;
                begin_form_field_edit(field, true);
            }
            return;
        }
    }

    if (point_in_rect(x, y, g_connect_rect))
    {
        g_form_focus = FORM_FOCUS_CONNECT;
        g_form_editing = false;
        ensure_form_focus_visible();
        g_scale_dropdown_open = false;
        g_rdp_file_dropdown_open = false;
        virtualkeyboard_hide();
        start_connection();
        return;
    }

    if (point_in_rect(x, y, g_remember_rect))
    {
        g_form_focus = FORM_FOCUS_REMEMBER;
        g_form_editing = false;
        ensure_form_focus_visible();
        g_remember_profile = !g_remember_profile;
        g_scale_dropdown_open = false;
        g_rdp_file_dropdown_open = false;
        virtualkeyboard_hide();
        set_status(g_remember_profile ? "Connection will be remembered" :
                                        "Connection will not be saved");
    }
}

static void reset_form_touch_scroll(void)
{
    g_form_touch_active = false;
    g_form_touch_scrolled = false;
    g_form_touch_id = TOUCH_ID_INVALID;
    g_form_touch_down_x = 0.0f;
    g_form_touch_down_y = 0.0f;
    g_form_touch_last_y = 0.0f;
}

static void handle_form_touch_event(int screen_type, screen_event_t screen_event,
                                    float x, float y)
{
    const int touch_id = screen_event_touch_id(screen_event);

    if (screen_type == SCREEN_EVENT_MTOUCH_TOUCH)
    {
        g_form_touch_active = true;
        g_form_touch_scrolled = false;
        g_form_touch_id = touch_id;
        g_form_touch_down_x = x;
        g_form_touch_down_y = y;
        g_form_touch_last_y = y;
        return;
    }

    if (!g_form_touch_active || touch_id != g_form_touch_id)
    {
        if (screen_type == SCREEN_EVENT_MTOUCH_RELEASE)
            handle_form_touch(x, y);
        return;
    }

    if (screen_type == SCREEN_EVENT_MTOUCH_MOVE)
    {
        const float total_dx = x - g_form_touch_down_x;
        const float total_dy = y - g_form_touch_down_y;
        const float dy = y - g_form_touch_last_y;
        bool started_scroll = false;

        g_form_touch_last_y = y;
        if (!g_form_touch_scrolled &&
            fabsf(total_dy) > FORM_TOUCH_SCROLL_THRESHOLD &&
            fabsf(total_dy) >= fabsf(total_dx))
        {
            g_form_touch_scrolled = true;
            started_scroll = true;
            g_scale_dropdown_open = false;
            g_rdp_file_dropdown_open = false;
            virtualkeyboard_hide();
        }

        if (g_form_touch_scrolled)
            scroll_form_by((started_scroll ? total_dy : dy) *
                           FORM_TOUCH_SCROLL_SCALE);
        return;
    }

    if (screen_type == SCREEN_EVENT_MTOUCH_RELEASE)
    {
        const bool was_scrolled = g_form_touch_scrolled;

        reset_form_touch_scroll();
        if (!was_scrolled)
            handle_form_touch(x, y);
    }
}

static TouchPoint* find_touch_point(int touch_id)
{
    size_t i;

    for (i = 0; i < ARRAY_COUNT(g_touch_points); i++)
    {
        if (g_touch_points[i].active && g_touch_points[i].id == touch_id)
            return &g_touch_points[i];
    }

    return NULL;
}

static TouchPoint* create_touch_point(int touch_id, float x, float y, uint64_t now_ms)
{
    size_t i;

    for (i = 0; i < ARRAY_COUNT(g_touch_points); i++)
    {
        if (!g_touch_points[i].active)
        {
            TouchPoint* touch = &g_touch_points[i];
            memset(touch, 0, sizeof(*touch));
            touch->active = true;
            touch->id = touch_id;
            touch->x = x;
            touch->y = y;
            touch->last_x = x;
            touch->last_y = y;
            touch->down_x = x;
            touch->down_y = y;
            touch->down_ms = now_ms;
            return touch;
        }
    }

    main_debug_log_printf("touchpad_touch_overflow id=%d x=%.2f y=%.2f", touch_id, x, y);
    return NULL;
}

static TouchPoint* upsert_touch_point(int touch_id, float x, float y, uint64_t now_ms)
{
    TouchPoint* touch = find_touch_point(touch_id);

    if (touch)
        return touch;
    return create_touch_point(touch_id, x, y, now_ms);
}

static void remove_touch_point(int touch_id)
{
    TouchPoint* touch = find_touch_point(touch_id);

    if (touch)
        memset(touch, 0, sizeof(*touch));
}

static int active_touch_count(void)
{
    int count = 0;
    size_t i;

    for (i = 0; i < ARRAY_COUNT(g_touch_points); i++)
    {
        if (g_touch_points[i].active)
            count++;
    }

    return count;
}

static bool two_touch_centroid(float* out_x, float* out_y)
{
    int count = 0;
    float x = 0.0f;
    float y = 0.0f;
    size_t i;

    for (i = 0; i < ARRAY_COUNT(g_touch_points); i++)
    {
        if (!g_touch_points[i].active)
            continue;

        x += g_touch_points[i].x;
        y += g_touch_points[i].y;
        count++;
        if (count == 2)
            break;
    }

    if (count < 2)
        return false;

    *out_x = x * 0.5f;
    *out_y = y * 0.5f;
    return true;
}

static bool send_rdp_button_click(unsigned int down_flag, unsigned int up_flag,
                                  const char* log_name)
{
    bool ok;

    if (!g_rdp || !ensure_rdp_pointer_initialized())
        return false;

    flush_pending_rdp_pointer_move(true);
    ok = send_rdp_pointer_move();
    if (ok)
        ok = rdp_client_send_mouse(g_rdp, down_flag, g_rdp_pointer_x, g_rdp_pointer_y);
    if (ok)
        ok = rdp_client_send_mouse(g_rdp, up_flag, g_rdp_pointer_x, g_rdp_pointer_y);

    if (!ok)
    {
        set_status("Input queue busy");
        return false;
    }

    main_debug_log_printf("touchpad_%s pointer=%d,%d", log_name,
                          g_rdp_pointer_x, g_rdp_pointer_y);
    return true;
}

static bool send_rdp_touchpad_tap(void)
{
    return send_rdp_button_click(RDP_MOUSE_LEFT_DOWN, RDP_MOUSE_LEFT_UP, "tap");
}

static bool send_rdp_touchpad_right_click(void)
{
    return send_rdp_button_click(RDP_MOUSE_RIGHT_DOWN, RDP_MOUSE_RIGHT_UP, "right_click");
}

static int screen_dpad_buttons(void)
{
    return SCREEN_DPAD_UP_GAME_BUTTON |
           SCREEN_DPAD_DOWN_GAME_BUTTON |
           SCREEN_DPAD_LEFT_GAME_BUTTON |
           SCREEN_DPAD_RIGHT_GAME_BUTTON;
}

static int screen_relative_primary_buttons(int screen_type, int buttons)
{
    if (screen_type == SCREEN_EVENT_POINTER)
        return buttons & (SCREEN_LEFT_MOUSE_BUTTON | SCREEN_RIGHT_MOUSE_BUTTON);

    return buttons & ~screen_dpad_buttons();
}

static bool is_screen_relative_input_type(int screen_type)
{
    return screen_type == SCREEN_EVENT_POINTER ||
           screen_type == SCREEN_EVENT_JOG ||
           screen_type == SCREEN_EVENT_GAMEPAD ||
           screen_type == SCREEN_EVENT_JOYSTICK;
}

static bool screen_digital_direction_delta(int buttons, float* out_dx, float* out_dy)
{
    float dx = 0.0f;
    float dy = 0.0f;

    if (!out_dx || !out_dy)
        return false;

    if (buttons & SCREEN_DPAD_LEFT_GAME_BUTTON)
        dx -= PHYSICAL_TRACKPAD_DIGITAL_STEP;
    if (buttons & SCREEN_DPAD_RIGHT_GAME_BUTTON)
        dx += PHYSICAL_TRACKPAD_DIGITAL_STEP;
    if (buttons & SCREEN_DPAD_UP_GAME_BUTTON)
        dy -= PHYSICAL_TRACKPAD_DIGITAL_STEP;
    if (buttons & SCREEN_DPAD_DOWN_GAME_BUTTON)
        dy += PHYSICAL_TRACKPAD_DIGITAL_STEP;

    *out_dx = dx;
    *out_dy = dy;
    return dx != 0.0f || dy != 0.0f;
}

static bool screen_relative_displacement_delta(screen_event_t screen_event,
                                               int screen_type, int buttons,
                                               float* out_dx, float* out_dy)
{
    int displacement[2] = { 0, 0 };

    if (!out_dx || !out_dy)
        return false;

    if (screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_DISPLACEMENT,
                                     displacement) == 0 &&
        (displacement[0] != 0 || displacement[1] != 0))
    {
        *out_dx = (float)displacement[0];
        *out_dy = (float)displacement[1];
        return true;
    }

    if (screen_type != SCREEN_EVENT_POINTER &&
        screen_digital_direction_delta(buttons, out_dx, out_dy))
    {
        return true;
    }

    return false;
}

static void consume_sym_latch_for_screen_pointer(const char* reason)
{
    const bool sym_down = local_sym_down();
    const bool pending_sym = g_pending_sym_once;

    if (!sym_down && !pending_sym)
        return;

    consume_sym_latch();
    main_debug_log_printf("screen_input_sym_latch_consumed reason=%s local_sym=%s pending_sym=%s sym_drag=%s",
                          reason ? reason : "unknown",
                          sym_down ? "true" : "false",
                          pending_sym ? "true" : "false",
                          g_screen_pointer_sym_drag_active ? "true" : "false");
}

static void finish_screen_pointer_sym_drag(const char* reason)
{
    if (!g_screen_pointer_sym_drag_active)
        return;

    main_debug_log_printf("screen_input_sym_drag_end reason=%s pointer=%d,%d",
                          reason ? reason : "unknown",
                          g_rdp_pointer_x, g_rdp_pointer_y);
    finish_left_drag();
    g_screen_pointer_sym_drag_active = false;
}

static bool prepare_screen_pointer_delta(float dx, float dy,
                                         float* out_dx, float* out_dy,
                                         bool* out_apply)
{
    const float limit =
        PHYSICAL_TRACKPAD_CLICK_MAX_MOVE * PHYSICAL_TRACKPAD_CLICK_MAX_MOVE;

    if (!out_dx || !out_dy || !out_apply)
        return false;

    *out_dx = dx;
    *out_dy = dy;
    *out_apply = true;

    if (local_sym_down() || g_screen_pointer_sym_drag_active)
    {
        consume_sym_latch_for_screen_pointer("move");
        if (!g_screen_pointer_sym_drag_active)
        {
            if (!begin_left_drag())
            {
                if (g_screen_pointer_button_down)
                    g_screen_pointer_moved_while_down = true;
                *out_apply = false;
                return false;
            }

            g_screen_pointer_sym_drag_active = true;
            main_debug_log_printf("screen_input_sym_drag_begin dx=%.2f dy=%.2f pointer=%d,%d",
                                  dx, dy, g_rdp_pointer_x, g_rdp_pointer_y);
        }

        if (g_screen_pointer_button_down)
            g_screen_pointer_moved_while_down = true;
        return true;
    }

    if (g_pending_sym_once)
        consume_sym_latch_for_screen_pointer("move");

    if (!g_screen_pointer_button_down || g_screen_pointer_right_click_sent ||
        g_screen_pointer_moved_while_down)
    {
        return true;
    }

    g_screen_pointer_press_dx += dx;
    g_screen_pointer_press_dy += dy;
    if ((g_screen_pointer_press_dx * g_screen_pointer_press_dx) +
            (g_screen_pointer_press_dy * g_screen_pointer_press_dy) <= limit)
    {
        *out_apply = false;
        return true;
    }

    g_screen_pointer_moved_while_down = true;
    *out_dx = g_screen_pointer_press_dx;
    *out_dy = g_screen_pointer_press_dy;
    main_debug_log_printf("screen_input_press_move_cancel_click total_dx=%.2f total_dy=%.2f pointer=%d,%d",
                          *out_dx, *out_dy,
                          g_rdp_pointer_x, g_rdp_pointer_y);
    return true;
}

static bool apply_screen_pointer_delta(float dx, float dy)
{
    float move_dx = dx;
    float move_dy = dy;
    bool should_apply = true;

    if (!g_rdp || !ensure_rdp_pointer_initialized())
        return false;
    if (fabsf(dx) < 0.01f && fabsf(dy) < 0.01f)
        return true;

    if (!prepare_screen_pointer_delta(dx, dy, &move_dx, &move_dy, &should_apply))
        return false;
    if (!should_apply)
        return true;

    g_rdp_pointer_xf += move_dx * PHYSICAL_TRACKPAD_MOVE_SCALE;
    g_rdp_pointer_yf += move_dy * PHYSICAL_TRACKPAD_MOVE_SCALE;
    sync_rdp_pointer_ints();

    main_debug_log_printf("screen_pointer_move dx=%.2f dy=%.2f pointer=%d,%d pressed=%s moved=%s right_sent=%s sym_drag=%s",
                          move_dx, move_dy, g_rdp_pointer_x, g_rdp_pointer_y,
                          g_screen_pointer_button_down ? "true" : "false",
                          g_screen_pointer_moved_while_down ? "true" : "false",
                          g_screen_pointer_right_click_sent ? "true" : "false",
                          g_screen_pointer_sym_drag_active ? "true" : "false");

    schedule_rdp_pointer_move();
    return true;
}

static void reset_screen_pointer_press_state(void)
{
    g_screen_pointer_button_down = false;
    g_screen_pointer_moved_while_down = false;
    g_screen_pointer_right_click_sent = false;
    g_screen_pointer_down_ms = 0;
    g_screen_pointer_press_dx = 0.0f;
    g_screen_pointer_press_dy = 0.0f;
}

static void begin_screen_pointer_press(int screen_type, int buttons, uint64_t now_ms)
{
    const bool suppress_click = local_sym_down() || g_screen_pointer_sym_drag_active;

    if (g_screen_pointer_button_down)
        return;
    if (!g_rdp || !ensure_rdp_pointer_initialized())
        return;

    if (local_sym_down() || g_pending_sym_once)
        consume_sym_latch_for_screen_pointer("press");

    g_screen_pointer_button_down = true;
    g_screen_pointer_moved_while_down = suppress_click;
    g_screen_pointer_right_click_sent = false;
    g_screen_pointer_down_ms = now_ms;
    g_screen_pointer_press_dx = 0.0f;
    g_screen_pointer_press_dy = 0.0f;
    flush_pending_rdp_pointer_move(true);
    send_rdp_pointer_move();

    main_debug_log_printf("screen_input_press_begin type=%d buttons=0x%08x pointer=%d,%d suppress_click=%s sym_drag=%s",
                          screen_type, buttons, g_rdp_pointer_x, g_rdp_pointer_y,
                          suppress_click ? "true" : "false",
                          g_screen_pointer_sym_drag_active ? "true" : "false");
}

static void finish_screen_pointer_press(int screen_type, int buttons, uint64_t now_ms)
{
    const uint64_t elapsed_ms =
        (g_screen_pointer_down_ms == 0) ? 0 : (now_ms - g_screen_pointer_down_ms);

#ifndef VARIANT_g
    (void)elapsed_ms;
#endif

    if (!g_screen_pointer_button_down)
        return;

    if (!g_screen_pointer_right_click_sent && !g_screen_pointer_moved_while_down)
    {
        main_debug_log_printf("screen_input_press_click type=%d buttons=0x%08x elapsed=%llu pointer=%d,%d",
                              screen_type, buttons, (unsigned long long)elapsed_ms,
                              g_rdp_pointer_x, g_rdp_pointer_y);
        send_rdp_touchpad_tap();
    }
    else
    {
        main_debug_log_printf("screen_input_press_release type=%d buttons=0x%08x elapsed=%llu moved=%s right_sent=%s pointer=%d,%d",
                              screen_type, buttons,
                              (unsigned long long)elapsed_ms,
                              g_screen_pointer_moved_while_down ? "true" : "false",
                              g_screen_pointer_right_click_sent ? "true" : "false",
                              g_rdp_pointer_x, g_rdp_pointer_y);
    }

    reset_screen_pointer_press_state();
}

static void update_screen_pointer_timers(void)
{
    const uint64_t now_ms = monotonic_milliseconds();

    if (g_mode != APP_MODE_RDP || !g_screen_pointer_button_down ||
        g_screen_pointer_moved_while_down || g_screen_pointer_right_click_sent ||
        g_screen_pointer_down_ms == 0)
    {
        return;
    }

    if (now_ms - g_screen_pointer_down_ms < PHYSICAL_TRACKPAD_LONG_PRESS_MS)
        return;

    if (send_rdp_touchpad_right_click())
    {
        g_screen_pointer_right_click_sent = true;
        g_screen_pointer_moved_while_down = true;
        main_debug_log_printf("screen_input_long_press_right_click elapsed=%llu pointer=%d,%d",
                              (unsigned long long)(now_ms - g_screen_pointer_down_ms),
                              g_rdp_pointer_x, g_rdp_pointer_y);
    }
}

static void log_relative_input_event(screen_event_t screen_event, int screen_type)
{
#ifdef VARIANT_g
    int position[2] = { 0, 0 };
    int displacement[2] = { 0, 0 };
    int analog0[3] = { 0, 0, 0 };
    int analog1[3] = { 0, 0, 0 };
    int buttons = 0;
    int modifiers = 0;
    bool have_position;
    bool have_displacement;
    bool have_analog0;
    bool have_analog1;

    have_position =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_POSITION,
                                     position) == 0;
    have_displacement =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_DISPLACEMENT,
                                     displacement) == 0;
    have_analog0 =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_ANALOG0,
                                     analog0) == 0;
    have_analog1 =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_ANALOG1,
                                     analog1) == 0;
    screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_BUTTONS, &buttons);
    screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_MODIFIERS, &modifiers);

    main_debug_log_printf("screen_input type=%d buttons=0x%08x modifiers=0x%08x pos=%s%d,%d displacement=%s%d,%d analog0=%s%d,%d,%d analog1=%s%d,%d,%d",
                          screen_type, buttons, modifiers,
                          have_position ? "" : "n/a:",
                          have_position ? position[0] : 0,
                          have_position ? position[1] : 0,
                          have_displacement ? "" : "n/a:",
                          have_displacement ? displacement[0] : 0,
                          have_displacement ? displacement[1] : 0,
                          have_analog0 ? "" : "n/a:",
                          have_analog0 ? analog0[0] : 0,
                          have_analog0 ? analog0[1] : 0,
                          have_analog0 ? analog0[2] : 0,
                          have_analog1 ? "" : "n/a:",
                          have_analog1 ? analog1[0] : 0,
                          have_analog1 ? analog1[1] : 0,
                          have_analog1 ? analog1[2] : 0);
#else
    (void)screen_event;
    (void)screen_type;
#endif
}

static void handle_form_relative_input_event(int screen_type, bool have_delta,
                                             float dx, float dy,
                                             bool have_buttons, int buttons)
{
    int previous_primary;
    int current_primary;

    previous_primary = screen_relative_primary_buttons(screen_type,
                                                       g_screen_pointer_last_buttons);
    current_primary = have_buttons ?
                      screen_relative_primary_buttons(screen_type, buttons) :
                      previous_primary;

    if (current_primary && !previous_primary)
    {
        reset_form_trackpad_navigation();
        activate_form_focus(false);
        g_form_trackpad_render_requested = true;
        main_debug_log_printf("form_trackpad_click focus=%d dropdown=%s",
                              (int)g_form_focus,
                              (g_scale_dropdown_open || g_rdp_file_dropdown_open) ? "true" : "false");
        return;
    }

    if (current_primary || !have_delta)
        return;

    if (fabsf(dy) < 0.01f)
        return;

    if (fabsf(dx) > fabsf(dy) * FORM_TRACKPAD_HORIZONTAL_REJECT_RATIO)
        return;

    if ((g_form_trackpad_y_accum > 0.0f && dy < 0.0f) ||
        (g_form_trackpad_y_accum < 0.0f && dy > 0.0f))
        g_form_trackpad_y_accum = 0.0f;

    if ((g_form_trackpad_pending_steps > 0 && dy < 0.0f) ||
        (g_form_trackpad_pending_steps < 0 && dy > 0.0f))
    {
        g_form_trackpad_pending_steps = 0;
        g_form_trackpad_next_nav_ms = 0;
    }

    g_form_trackpad_y_accum += dy;
    g_form_trackpad_render_requested = true;
    main_debug_log_printf("form_trackpad_move dx=%.2f dy=%.2f accum=%.2f focus=%d dropdown=%s",
                          dx, dy, g_form_trackpad_y_accum, (int)g_form_focus,
                          (g_scale_dropdown_open || g_rdp_file_dropdown_open) ? "true" : "false");

    while (g_form_trackpad_y_accum >= FORM_TRACKPAD_NAV_THRESHOLD)
    {
        enqueue_form_trackpad_navigation_step(1);
        g_form_trackpad_y_accum -= FORM_TRACKPAD_NAV_THRESHOLD;
    }
    while (g_form_trackpad_y_accum <= -FORM_TRACKPAD_NAV_THRESHOLD)
    {
        enqueue_form_trackpad_navigation_step(-1);
        g_form_trackpad_y_accum += FORM_TRACKPAD_NAV_THRESHOLD;
    }

    (void)process_form_trackpad_navigation_queue(false);
}

static void handle_screen_relative_input_event(screen_event_t screen_event, int screen_type)
{
    int position[2] = { 0, 0 };
    int displacement[2] = { 0, 0 };
    int buttons = g_screen_pointer_last_buttons;
    bool have_position;
    bool had_position = g_screen_pointer_have_position;
    bool have_displacement;
    bool have_buttons;
    bool have_delta = false;
    float dx = 0.0f;
    float dy = 0.0f;
    int previous_primary;
    int current_primary;
    const uint64_t now_ms = monotonic_milliseconds();

    log_relative_input_event(screen_event, screen_type);

    have_position =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_POSITION,
                                     position) == 0;
    have_displacement =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_DISPLACEMENT,
                                     displacement) == 0;
    have_buttons =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_BUTTONS,
                                     &buttons) == 0;

    if (have_displacement && (displacement[0] != 0 || displacement[1] != 0))
    {
        dx = (float)displacement[0];
        dy = (float)displacement[1];
        have_delta = true;
    }
    else if (screen_type != SCREEN_EVENT_POINTER &&
             screen_digital_direction_delta(buttons, &dx, &dy))
    {
        have_delta = true;
    }
    else if (have_position && had_position)
    {
        dx = (float)(position[0] - g_screen_pointer_last_x);
        dy = (float)(position[1] - g_screen_pointer_last_y);
        have_delta = (dx != 0.0f || dy != 0.0f);
    }

    if (have_position)
    {
        g_screen_pointer_have_position = true;
        g_screen_pointer_last_x = position[0];
        g_screen_pointer_last_y = position[1];
    }

    if (g_mode == APP_MODE_FORM)
    {
        handle_form_relative_input_event(screen_type, have_delta, dx, dy,
                                         have_buttons, buttons);
        if (have_buttons)
            g_screen_pointer_last_buttons = buttons;
        return;
    }

    if (g_mode != APP_MODE_RDP || !g_rdp)
    {
        if (have_buttons)
            g_screen_pointer_last_buttons = buttons;
        return;
    }

    previous_primary = screen_relative_primary_buttons(screen_type,
                                                       g_screen_pointer_last_buttons);
    current_primary = screen_relative_primary_buttons(screen_type, buttons);

    if (!current_primary && previous_primary && have_delta &&
        g_screen_pointer_button_down)
    {
        apply_screen_pointer_delta(dx, dy);
        have_delta = false;
    }

    if (current_primary && !previous_primary)
        begin_screen_pointer_press(screen_type, buttons, now_ms);
    else if (!current_primary && previous_primary)
        finish_screen_pointer_press(screen_type, buttons, now_ms);

    if (have_delta)
        apply_screen_pointer_delta(dx, dy);

    g_screen_pointer_last_buttons = buttons;
}

static bool begin_left_drag(void)
{
    bool ok;

    if (g_left_drag_active)
        return true;
    if (!g_rdp || !ensure_rdp_pointer_initialized())
        return false;

    flush_pending_rdp_pointer_move(true);
    ok = send_rdp_pointer_move();
    if (ok)
        ok = rdp_client_send_mouse(g_rdp, RDP_MOUSE_LEFT_DOWN,
                                   g_rdp_pointer_x, g_rdp_pointer_y);
    if (!ok)
    {
        set_status("Input queue busy");
        return false;
    }

    g_left_drag_active = true;
    main_debug_log_printf("touchpad_drag_begin pointer=%d,%d",
                          g_rdp_pointer_x, g_rdp_pointer_y);
    return true;
}

static void finish_left_drag(void)
{
    if (!g_left_drag_active)
        return;

    flush_pending_rdp_pointer_move(true);
    if (g_rdp)
    {
        if (!rdp_client_send_mouse(g_rdp, RDP_MOUSE_LEFT_UP,
                                   g_rdp_pointer_x, g_rdp_pointer_y))
            set_status("Input queue busy");
    }

    main_debug_log_printf("touchpad_drag_end pointer=%d,%d",
                          g_rdp_pointer_x, g_rdp_pointer_y);
    g_left_drag_active = false;
}

static void finish_touch_sym_drag(const char* reason)
{
    if (!g_touch_sym_drag_active)
        return;

    main_debug_log_printf("touchpad_sym_drag_end reason=%s pointer=%d,%d",
                          reason ? reason : "unknown",
                          g_rdp_pointer_x, g_rdp_pointer_y);
    finish_left_drag();
    g_touch_sym_drag_active = false;
}

static bool touch_motion_exceeds_drag_threshold(const TouchPoint* touch,
                                                float x, float y)
{
    const float limit = TOUCHPAD_TAP_MAX_MOVE * TOUCHPAD_TAP_MAX_MOVE;

    if (!touch)
        return false;

    return distance_squared(x, y, touch->down_x, touch->down_y) > limit;
}

static bool begin_touch_drag_from_motion(TouchPoint* touch, float x, float y)
{
    if (!touch || g_touch_mode != RDP_TOUCH_MODE_POINTER ||
        g_touch_suppress_until_release || g_long_press_sent ||
        !touch->sym_drag_candidate || !local_sym_down())
    {
        return false;
    }

    if (!touch_motion_exceeds_drag_threshold(touch, x, y))
        return false;

    if (!begin_left_drag())
    {
        g_pointer_gesture_moved = true;
        return false;
    }

    g_touch_mode = RDP_TOUCH_MODE_DRAG;
    g_pointer_gesture_moved = true;
    g_touch_sym_drag_active = true;
    main_debug_log_printf("touchpad_drag_begin_by_move id=%d total_dx=%.2f total_dy=%.2f pointer=%d,%d",
                          touch->id, x - touch->down_x, y - touch->down_y,
                          g_rdp_pointer_x, g_rdp_pointer_y);
    return true;
}

static bool apply_pointer_delta(TouchPoint* touch, float x, float y, bool force_remote)
{
    float dx;
    float dy;

    if (!touch || !ensure_rdp_pointer_initialized())
        return false;

    dx = x - touch->last_x;
    dy = y - touch->last_y;

    touch->x = x;
    touch->y = y;
    touch->last_x = x;
    touch->last_y = y;

    if (fabsf(dx) < 0.01f && fabsf(dy) < 0.01f)
        return true;

    g_rdp_pointer_xf += dx * TOUCHPAD_MOVE_SCALE;
    g_rdp_pointer_yf += -dy * TOUCHPAD_MOVE_SCALE;
    sync_rdp_pointer_ints();

    main_debug_log_printf("touchpad_move id=%d dx=%.2f dy=%.2f pointer=%d,%d mode=%d moved=%s",
                          touch->id, dx, dy, g_rdp_pointer_x, g_rdp_pointer_y,
                          (int)g_touch_mode,
                          g_pointer_gesture_moved ? "true" : "false");

    if (force_remote)
        return send_rdp_pointer_move();

    schedule_rdp_pointer_move();
    return true;
}

static void send_scroll_steps(bool horizontal, bool negative, int steps)
{
    int i;

    if (steps <= 0)
        return;

    flush_pending_rdp_pointer_move(true);
    for (i = 0; i < steps; i++)
    {
        if (!rdp_client_send_wheel(g_rdp, horizontal, negative,
                                   TOUCHPAD_WHEEL_ROTATION,
                                   g_rdp_pointer_x, g_rdp_pointer_y))
        {
            set_status("Input queue busy");
            break;
        }
    }

    main_debug_log_printf("touchpad_scroll axis=%s negative=%s steps=%d pointer=%d,%d",
                          horizontal ? "horizontal" : "vertical",
                          negative ? "true" : "false", steps,
                          g_rdp_pointer_x, g_rdp_pointer_y);
}

static void begin_scroll_mode(void)
{
    float cx = 0.0f;
    float cy = 0.0f;

    finish_touch_sym_drag("scroll_begin");
    finish_left_drag();
    if (!two_touch_centroid(&cx, &cy))
        return;

    g_touch_mode = RDP_TOUCH_MODE_SCROLL;
    g_primary_touch_id = TOUCH_ID_INVALID;
    g_pointer_gesture_moved = true;
    g_long_press_sent = false;
    g_scroll_last_x = cx;
    g_scroll_last_y = cy;
    g_scroll_accum_x = 0.0f;
    g_scroll_accum_y = 0.0f;
    main_debug_log_printf("touchpad_scroll_begin touches=%d centroid=%.2f,%.2f pointer=%d,%d",
                          active_touch_count(), cx, cy,
                          g_rdp_pointer_x, g_rdp_pointer_y);
}

static void update_scroll_mode(void)
{
    float cx = 0.0f;
    float cy = 0.0f;

    if (!two_touch_centroid(&cx, &cy))
        return;

    g_scroll_accum_x += cx - g_scroll_last_x;
    g_scroll_accum_y += cy - g_scroll_last_y;
    g_scroll_last_x = cx;
    g_scroll_last_y = cy;

    while (g_scroll_accum_y >= TOUCHPAD_SCROLL_STEP_PIXELS)
    {
        send_scroll_steps(false, true, 1);
        g_scroll_accum_y -= TOUCHPAD_SCROLL_STEP_PIXELS;
    }

    while (g_scroll_accum_y <= -TOUCHPAD_SCROLL_STEP_PIXELS)
    {
        send_scroll_steps(false, false, 1);
        g_scroll_accum_y += TOUCHPAD_SCROLL_STEP_PIXELS;
    }

    while (g_scroll_accum_x >= TOUCHPAD_SCROLL_STEP_PIXELS)
    {
        send_scroll_steps(true, true, 1);
        g_scroll_accum_x -= TOUCHPAD_SCROLL_STEP_PIXELS;
    }

    while (g_scroll_accum_x <= -TOUCHPAD_SCROLL_STEP_PIXELS)
    {
        send_scroll_steps(true, false, 1);
        g_scroll_accum_x += TOUCHPAD_SCROLL_STEP_PIXELS;
    }
}

static void begin_pointer_mode(TouchPoint* touch, uint64_t now_ms)
{
    g_primary_touch_id = touch->id;
    g_pointer_down_ms = now_ms;
    g_pointer_gesture_moved = touch->sym_drag_candidate;
    g_long_press_sent = false;
    g_touch_mode = RDP_TOUCH_MODE_POINTER;

    main_debug_log_printf("touchpad_pointer_begin id=%d screen=%.2f,%.2f mode=%d sym_drag=%s",
                          touch->id, touch->x, touch->y,
                          (int)g_touch_mode,
                          touch->sym_drag_candidate ? "true" : "false");

    send_rdp_pointer_move();
}

static void reset_touch_mode_if_idle(void)
{
    if (active_touch_count() != 0)
        return;

    g_touch_mode = RDP_TOUCH_MODE_NONE;
    g_primary_touch_id = TOUCH_ID_INVALID;
    g_touch_suppress_until_release = false;
    g_pointer_gesture_moved = false;
    g_long_press_sent = false;
    g_pointer_down_ms = 0;
    g_scroll_accum_x = 0.0f;
    g_scroll_accum_y = 0.0f;
}

static void update_rdp_touch_timers(void)
{
    TouchPoint* touch;
    const uint64_t now_ms = monotonic_milliseconds();

    if (g_mode != APP_MODE_RDP || g_touch_mode != RDP_TOUCH_MODE_POINTER)
        return;
    if (g_long_press_sent || g_pointer_gesture_moved)
        return;

    touch = find_touch_point(g_primary_touch_id);
    if (!touch)
        return;
    if (now_ms - touch->down_ms < TOUCHPAD_LONG_PRESS_MS)
        return;

    if (send_rdp_touchpad_right_click())
    {
        g_long_press_sent = true;
        g_pointer_gesture_moved = true;
        main_debug_log_printf("touchpad_long_press id=%d elapsed=%llu pointer=%d,%d",
                              touch->id,
                              (unsigned long long)(now_ms - touch->down_ms),
                              g_rdp_pointer_x, g_rdp_pointer_y);
    }
}

static void handle_rdp_touch(int screen_type, int touch_id, float x, float y)
{
    TouchPoint* touch;
    const uint64_t now_ms = monotonic_milliseconds();

    if (!g_rdp)
        return;

    if (screen_type == SCREEN_EVENT_MTOUCH_TOUCH)
    {
        const bool sym_down_at_touch = local_sym_down();
        const bool pending_sym_at_touch = g_pending_sym_once;

        touch = upsert_touch_point(touch_id, x, y, now_ms);
        if (!touch || !ensure_rdp_pointer_initialized())
            return;

        touch->sym_drag_candidate = sym_down_at_touch;
        if (sym_down_at_touch || pending_sym_at_touch)
        {
            consume_sym_latch();
            main_debug_log_printf("touchpad_sym_latch_consumed id=%d local_sym=%s pending_sym=%s drag_candidate=%s",
                                  touch_id,
                                  sym_down_at_touch ? "true" : "false",
                                  pending_sym_at_touch ? "true" : "false",
                                  touch->sym_drag_candidate ? "true" : "false");
        }

        main_debug_log_printf("touchpad_touch id=%d screen=%.2f,%.2f touches=%d mode=%d suppress=%s sym_drag=%s",
                              touch_id, x, y, active_touch_count(),
                              (int)g_touch_mode,
                              g_touch_suppress_until_release ? "true" : "false",
                              touch->sym_drag_candidate ? "true" : "false");

        if (active_touch_count() >= 2)
        {
            begin_scroll_mode();
            return;
        }

        if (!g_touch_suppress_until_release)
        {
            begin_pointer_mode(touch, now_ms);
            if (g_touch_sym_drag_active && local_sym_down() &&
                touch->sym_drag_candidate)
            {
                g_touch_mode = RDP_TOUCH_MODE_DRAG;
                g_pointer_gesture_moved = true;
                main_debug_log_printf("touchpad_sym_drag_resume id=%d pointer=%d,%d",
                                      touch_id, g_rdp_pointer_x, g_rdp_pointer_y);
            }
        }
        return;
    }

    touch = find_touch_point(touch_id);
    if (!touch)
    {
        if (screen_type == SCREEN_EVENT_MTOUCH_MOVE)
            upsert_touch_point(touch_id, x, y, now_ms);
        main_debug_log_printf("touchpad_missing id=%d type=%d screen=%.2f,%.2f",
                              touch_id, screen_type, x, y);
        return;
    }

    if (screen_type == SCREEN_EVENT_MTOUCH_MOVE)
    {
        if (g_touch_mode == RDP_TOUCH_MODE_SCROLL || active_touch_count() >= 2)
        {
            touch->x = x;
            touch->y = y;
            if (g_touch_mode != RDP_TOUCH_MODE_SCROLL)
                begin_scroll_mode();
            else
                update_scroll_mode();
            return;
        }

        if (!g_touch_suppress_until_release &&
            touch->id == g_primary_touch_id &&
            g_touch_mode == RDP_TOUCH_MODE_POINTER)
        {
            if (touch->sym_drag_candidate)
            {
                touch->x = x;
                touch->y = y;
                if (begin_touch_drag_from_motion(touch, x, y))
                    apply_pointer_delta(touch, x, y, false);
            }
            else
            {
                if (touch_motion_exceeds_drag_threshold(touch, x, y))
                    g_pointer_gesture_moved = true;
                apply_pointer_delta(touch, x, y, false);
            }
        }
        else if (!g_touch_suppress_until_release &&
                 touch->id == g_primary_touch_id &&
                 g_touch_mode == RDP_TOUCH_MODE_DRAG)
        {
            apply_pointer_delta(touch, x, y, false);
        }
        return;
    }

    if (screen_type == SCREEN_EVENT_MTOUCH_RELEASE)
    {
        main_debug_log_printf("touchpad_release id=%d screen=%.2f,%.2f touches=%d mode=%d moved=%s long=%s",
                              touch_id, x, y, active_touch_count(),
                              (int)g_touch_mode,
                              g_pointer_gesture_moved ? "true" : "false",
                              g_long_press_sent ? "true" : "false");

        if (g_touch_mode == RDP_TOUCH_MODE_SCROLL || active_touch_count() >= 2)
        {
            touch->x = x;
            touch->y = y;
            if (g_touch_mode == RDP_TOUCH_MODE_SCROLL)
                update_scroll_mode();
            remove_touch_point(touch_id);
            if (active_touch_count() > 0)
                g_touch_suppress_until_release = true;
            reset_touch_mode_if_idle();
            return;
        }

        if (touch->id == g_primary_touch_id &&
            (g_touch_mode == RDP_TOUCH_MODE_POINTER ||
             g_touch_mode == RDP_TOUCH_MODE_DRAG))
        {
            if (g_touch_mode == RDP_TOUCH_MODE_POINTER && !g_long_press_sent &&
                touch->sym_drag_candidate)
            {
                begin_touch_drag_from_motion(touch, x, y);
            }

            if (g_touch_mode == RDP_TOUCH_MODE_DRAG)
            {
                apply_pointer_delta(touch, x, y, true);
                if (g_touch_sym_drag_active && local_sym_down())
                {
                    main_debug_log_printf("touchpad_sym_drag_release_keepalive id=%d pointer=%d,%d",
                                          touch_id,
                                          g_rdp_pointer_x, g_rdp_pointer_y);
                }
                else
                {
                    finish_touch_sym_drag("touch_release");
                    finish_left_drag();
                }
            }
            else if (!g_pointer_gesture_moved && !g_long_press_sent)
            {
                send_rdp_touchpad_tap();
            }
        }

        remove_touch_point(touch_id);
        reset_touch_mode_if_idle();
    }
}

static void handle_touch_event(int screen_type, screen_event_t screen_event)
{
    float x = 0.0f;
    float y = 0.0f;
    int touch_id = 0;

    if (!screen_event_position(screen_event, &x, &y))
        return;

    if (g_mode == APP_MODE_FORM)
    {
        handle_form_touch_event(screen_type, screen_event, x, y);
        return;
    }

    if ((g_mode == APP_MODE_CONNECTING || g_mode == APP_MODE_ERROR) &&
        screen_type == SCREEN_EVENT_MTOUCH_RELEASE)
    {
        layout_back_button(false);
        if (point_in_rect(x, y, g_back_rect))
        {
            return_to_form();
            return;
        }
    }

    if (g_mode == APP_MODE_RDP)
    {
        touch_id = screen_event_touch_id(screen_event);
        handle_rdp_touch(screen_type, touch_id, x, y);
    }
}

static void handle_screen_event(bps_event_t* event)
{
    screen_event_t screen_event = screen_event_get_event(event);
    int screen_type = 0;

    screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_TYPE, &screen_type);

    switch (screen_type)
    {
        case SCREEN_EVENT_KEYBOARD:
            handle_key_event(screen_event);
            break;
        case SCREEN_EVENT_MTOUCH_TOUCH:
        case SCREEN_EVENT_MTOUCH_MOVE:
        case SCREEN_EVENT_MTOUCH_RELEASE:
            handle_touch_event(screen_type, screen_event);
            break;
        case SCREEN_EVENT_JOG:
        case SCREEN_EVENT_POINTER:
        case SCREEN_EVENT_GAMEPAD:
        case SCREEN_EVENT_JOYSTICK:
            handle_screen_relative_input_event(screen_event, screen_type);
            break;
        case SCREEN_EVENT_INPUT:
        case SCREEN_EVENT_INPUT_CONTROL:
            log_relative_input_event(screen_event, screen_type);
            break;
        default:
            break;
    }
}

static void clear_pending_touch_moves(PendingTouchMove* moves)
{
    if (moves)
        memset(moves, 0, sizeof(PendingTouchMove) * MAX_TOUCH_POINTS);
}

static PendingTouchMove* find_pending_touch_move(PendingTouchMove* moves, int touch_id)
{
    size_t i;

    if (!moves)
        return NULL;

    for (i = 0; i < MAX_TOUCH_POINTS; i++)
    {
        if (moves[i].active && moves[i].touch_id == touch_id)
            return &moves[i];
    }

    return NULL;
}

static PendingTouchMove* allocate_pending_touch_move(PendingTouchMove* moves)
{
    size_t i;

    if (!moves)
        return NULL;

    for (i = 0; i < MAX_TOUCH_POINTS; i++)
    {
        if (!moves[i].active)
            return &moves[i];
    }

    return NULL;
}

static bool queue_pending_touch_move(PendingTouchMove* moves, int touch_id,
                                     float x, float y)
{
    PendingTouchMove* move = find_pending_touch_move(moves, touch_id);

    if (!move)
        move = allocate_pending_touch_move(moves);
    if (!move)
        return false;

    if (!move->active)
    {
        memset(move, 0, sizeof(*move));
        move->active = true;
        move->touch_id = touch_id;
    }

    move->x = x;
    move->y = y;
    move->count++;
    return true;
}

static bool queue_pending_touch_move_from_event(PendingTouchMove* moves,
                                                screen_event_t screen_event)
{
    float x = 0.0f;
    float y = 0.0f;
    const int touch_id = screen_event_touch_id(screen_event);

    if (!screen_event_position(screen_event, &x, &y))
        return false;

    if (!queue_pending_touch_move(moves, touch_id, x, y))
    {
        main_debug_log_printf("touchpad_move_coalesce_full id=%d x=%.2f y=%.2f",
                              touch_id, x, y);
        handle_rdp_touch(SCREEN_EVENT_MTOUCH_MOVE, touch_id, x, y);
    }

    return true;
}

static void flush_pending_touch_moves(PendingTouchMove* moves)
{
    size_t i;

    if (!moves)
        return;

    for (i = 0; i < MAX_TOUCH_POINTS; i++)
    {
        if (!moves[i].active)
            continue;

        if (moves[i].count > 1)
        {
            main_debug_log_printf("touchpad_move_coalesced id=%d count=%u latest=%.2f,%.2f",
                                  moves[i].touch_id, moves[i].count,
                                  moves[i].x, moves[i].y);
        }

        handle_rdp_touch(SCREEN_EVENT_MTOUCH_MOVE, moves[i].touch_id,
                         moves[i].x, moves[i].y);
        memset(&moves[i], 0, sizeof(moves[i]));
    }
}

static void clear_pending_relative_move(PendingRelativeMove* move)
{
    if (move)
        memset(move, 0, sizeof(*move));
}

static bool queue_pending_relative_move(PendingRelativeMove* move, int screen_type,
                                        float dx, float dy)
{
    if (!move || (fabsf(dx) < 0.01f && fabsf(dy) < 0.01f))
        return false;

    if (!move->active)
    {
        memset(move, 0, sizeof(*move));
        move->active = true;
        move->screen_type = screen_type;
    }

    if (move->screen_type != screen_type)
        return false;

    move->dx += dx;
    move->dy += dy;
    move->count++;
    return true;
}

static bool queue_pending_relative_move_from_event(PendingRelativeMove* move,
                                                   screen_event_t screen_event,
                                                   int screen_type)
{
    int buttons = g_screen_pointer_last_buttons;
    int previous_primary;
    int current_primary;
    float dx = 0.0f;
    float dy = 0.0f;
    const bool have_buttons =
        screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_BUTTONS,
                                     &buttons) == 0;

    previous_primary = screen_relative_primary_buttons(screen_type,
                                                       g_screen_pointer_last_buttons);
    current_primary = screen_relative_primary_buttons(screen_type, buttons);
    if (previous_primary != current_primary)
        return false;

    if (!screen_relative_displacement_delta(screen_event, screen_type, buttons,
                                            &dx, &dy))
    {
        return false;
    }

    if (!queue_pending_relative_move(move, screen_type, dx, dy))
        return false;

    if (have_buttons)
        g_screen_pointer_last_buttons = buttons;
    return true;
}

static void flush_pending_relative_move(PendingRelativeMove* move)
{
    if (!move || !move->active)
        return;

    if (move->count > 1)
    {
        main_debug_log_printf("screen_input_move_coalesced type=%d count=%u dx=%.2f dy=%.2f",
                              move->screen_type, move->count,
                              move->dx, move->dy);
    }

    apply_screen_pointer_delta(move->dx, move->dy);
    memset(move, 0, sizeof(*move));
}

static int initialize_gl_resources(void)
{
    const char* rect_vertex =
        "attribute vec2 a_position;"
        "void main() {"
        "  gl_Position = vec4(a_position, 0.0, 1.0);"
        "}";
    const char* rect_fragment =
        "precision mediump float;"
        "uniform vec4 u_color;"
        "void main() {"
        "  gl_FragColor = u_color;"
        "}";
    const char* texture_vertex =
        "attribute vec2 a_position;"
        "attribute vec2 a_texcoord;"
        "varying vec2 v_texcoord;"
        "void main() {"
        "  gl_Position = vec4(a_position, 0.0, 1.0);"
        "  v_texcoord = a_texcoord;"
        "}";
    const char* texture_fragment =
        "precision mediump float;"
        "varying vec2 v_texcoord;"
        "uniform sampler2D u_texture;"
        "void main() {"
        "  gl_FragColor = texture2D(u_texture, v_texcoord);"
        "}";

    update_surface_size();

    g_rect_program = create_program(rect_vertex, rect_fragment);
    if (!g_rect_program)
        return EXIT_FAILURE;

    g_rect_position_loc = glGetAttribLocation(g_rect_program, "a_position");
    g_rect_color_loc = glGetUniformLocation(g_rect_program, "u_color");

    g_texture_program = create_program(texture_vertex, texture_fragment);
    if (!g_texture_program)
        return EXIT_FAILURE;

    g_texture_position_loc = glGetAttribLocation(g_texture_program, "a_position");
    g_texture_coord_loc = glGetAttribLocation(g_texture_program, "a_texcoord");
    g_texture_sampler_loc = glGetUniformLocation(g_texture_program, "u_texture");

    glGenTextures(1, &g_rdp_texture);
    glBindTexture(GL_TEXTURE_2D, g_rdp_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &g_max_texture_size);
    if (g_max_texture_size <= 0)
        g_max_texture_size = RDP_MAX_DIMENSION;

    g_font = bbutil_load_font(BBUTIL_DEFAULT_FONT, UI_FONT_POINT_SIZE, UI_FONT_DPI);
    if (!g_font)
        fprintf(stderr, "Font load failed; UI text will not render\n");

    glClearColor(0.055f, 0.07f, 0.085f, 1.0f);
    return EXIT_SUCCESS;
}

static void shutdown_gl_resources(void)
{
    if (g_font)
    {
        bbutil_destroy_font(g_font);
        g_font = NULL;
    }

    if (g_rdp_texture)
    {
        glDeleteTextures(1, &g_rdp_texture);
        g_rdp_texture = 0;
    }

    if (g_texture_program)
    {
        glDeleteProgram(g_texture_program);
        g_texture_program = 0;
    }

    if (g_rect_program)
    {
        glDeleteProgram(g_rect_program);
        g_rect_program = 0;
    }
}

int main(int argc, char* argv[])
{
    bool keyboard_events_requested = false;
    bool screen_events_requested = false;
    (void)argc;
    (void)argv;

    if (screen_create_context(&g_screen_context, 0) != 0)
    {
        fprintf(stderr, "screen_create_context failed\n");
        return EXIT_FAILURE;
    }

    if (BPS_SUCCESS != bps_initialize())
    {
        fprintf(stderr, "bps_initialize failed\n");
        screen_destroy_context(g_screen_context);
        return EXIT_FAILURE;
    }

    if (EXIT_SUCCESS != bbutil_init_egl(g_screen_context))
    {
        fprintf(stderr, "bbutil_init_egl failed\n");
        bbutil_terminate();
        screen_destroy_context(g_screen_context);
        bps_shutdown();
        return EXIT_FAILURE;
    }

    if (EXIT_SUCCESS != initialize_gl_resources())
    {
        fprintf(stderr, "initialize_gl_resources failed\n");
        shutdown_gl_resources();
        bbutil_terminate();
        screen_destroy_context(g_screen_context);
        bps_shutdown();
        return EXIT_FAILURE;
    }

    if (BPS_SUCCESS != screen_request_events(g_screen_context))
    {
        fprintf(stderr, "screen_request_events failed\n");
        shutdown_gl_resources();
        bbutil_terminate();
        screen_destroy_context(g_screen_context);
        bps_shutdown();
        return EXIT_FAILURE;
    }
    screen_events_requested = true;

    if (BPS_SUCCESS != navigator_request_events(0))
    {
        fprintf(stderr, "navigator_request_events failed\n");
        if (screen_events_requested)
            screen_stop_events(g_screen_context);
        shutdown_gl_resources();
        bbutil_terminate();
        screen_destroy_context(g_screen_context);
        bps_shutdown();
        return EXIT_FAILURE;
    }

    if (BPS_SUCCESS == virtualkeyboard_request_events(0))
        keyboard_events_requested = true;
    else
        fprintf(stderr, "virtualkeyboard_request_events failed\n");
    navigator_rotation_lock(false);
    load_connection_profile();
    refresh_rdp_file_list();
    ensure_selected_rdp_file_loaded();

    while (!g_exit_application)
    {
        bps_event_t* event = NULL;
        bool waited_for_event = false;
        int events_this_frame = 0;
        PendingTouchMove pending_touch_moves[MAX_TOUCH_POINTS];
        PendingRelativeMove pending_relative_move;

        g_form_trackpad_render_requested = false;
        clear_pending_touch_moves(pending_touch_moves);
        clear_pending_relative_move(&pending_relative_move);

        for (;;)
        {
            const int timeout = waited_for_event ? 0 : FRAME_POLL_TIMEOUT_MS;
            const int max_events_this_frame =
                (g_mode == APP_MODE_FORM) ? FORM_MAX_BPS_EVENTS_PER_FRAME :
                                            MAX_BPS_EVENTS_PER_FRAME;
            waited_for_event = true;

            if (events_this_frame >= max_events_this_frame)
                break;

            if (BPS_SUCCESS != bps_get_event(&event, timeout))
            {
                fprintf(stderr, "bps_get_event failed\n");
                g_exit_application = 1;
                break;
            }

            if (!event)
                break;

            events_this_frame++;

            if (bps_event_get_domain(event) == screen_get_domain())
            {
                screen_event_t screen_event = screen_event_get_event(event);
                int screen_type = 0;

                screen_get_event_property_iv(screen_event, SCREEN_PROPERTY_TYPE,
                                             &screen_type);

                if (g_mode == APP_MODE_RDP &&
                    screen_type == SCREEN_EVENT_MTOUCH_MOVE &&
                    queue_pending_touch_move_from_event(pending_touch_moves,
                                                        screen_event))
                {
                    continue;
                }

                if (g_mode == APP_MODE_RDP &&
                    is_screen_relative_input_type(screen_type) &&
                    queue_pending_relative_move_from_event(&pending_relative_move,
                                                           screen_event,
                                                           screen_type))
                {
                    if (pending_relative_move.count >= MAX_RELATIVE_MOVES_PER_FRAME)
                        break;
                    continue;
                }

                flush_pending_touch_moves(pending_touch_moves);
                flush_pending_relative_move(&pending_relative_move);
                handle_screen_event(event);
                if (g_mode == APP_MODE_FORM && g_form_trackpad_render_requested)
                    break;
            }
            else if (bps_event_get_domain(event) == navigator_get_domain())
            {
                const int nav_code = bps_event_get_code(event);
                flush_pending_touch_moves(pending_touch_moves);
                flush_pending_relative_move(&pending_relative_move);
                main_debug_log_printf("navigator_event code=%d mode=%d toast_active=%s",
                                      nav_code, (int)g_mode,
                                      back_toast_active() ? "true" : "false");

                if (nav_code == NAVIGATOR_SYSKEY_PRESS)
                {
                    const int syskey = navigator_event_get_syskey_key(event);
                    const char* syskey_id = navigator_event_get_syskey_id(event);
                    const bool will_handle = (syskey == NAVIGATOR_SYSKEY_BACK);

                    main_debug_log_printf("navigator_syskey key=%d will_handle=%s",
                                          syskey, will_handle ? "true" : "false");

                    if (syskey_id)
                        navigator_syskey_press_response(syskey_id, will_handle);

                    if (will_handle)
                        handle_navigator_back();
                }
                else if (nav_code == NAVIGATOR_EXIT)
                {
                    main_debug_log_printf("navigator_exit_request mode=%d", (int)g_mode);
                    g_exit_application = 1;
                }
                else if (nav_code == NAVIGATOR_BACK)
                    handle_navigator_back();
            }
            else
            {
                flush_pending_touch_moves(pending_touch_moves);
                flush_pending_relative_move(&pending_relative_move);
            }
        }

        if (g_exit_application)
            break;

        flush_pending_touch_moves(pending_touch_moves);
        flush_pending_relative_move(&pending_relative_move);
        if (g_mode == APP_MODE_FORM)
            (void)process_form_trackpad_navigation_queue(false);
        update_rdp_touch_timers();
        update_screen_pointer_timers();
        flush_pending_rdp_pointer_move(false);
        render();
    }

    main_debug_log_printf("app_shutdown begin mode=%d has_rdp=%s has_stopping=%s",
                          (int)g_mode, g_rdp ? "true" : "false",
                          g_stopping_rdp ? "true" : "false");
    stop_rdp_session();
    main_debug_log_printf("app_shutdown after_stop");
    virtualkeyboard_hide();
    if (keyboard_events_requested)
        virtualkeyboard_stop_events(0);
    if (screen_events_requested)
        screen_stop_events(g_screen_context);
    bps_shutdown();
    shutdown_gl_resources();
    bbutil_terminate();
    screen_destroy_context(g_screen_context);
    main_debug_log_printf("app_shutdown complete");
    return EXIT_SUCCESS;
}
