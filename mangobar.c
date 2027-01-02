#define _GNU_SOURCE
#include <cairo/cairo.h>
#include <cjson/cJSON.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <net/if.h>
#include <pango/pango.h>
#include <pango/pangocairo.h>
#include <dirent.h>
#include <errno.h>
#include <fcft/fcft.h>
#include <fcntl.h>
#include <getopt.h>
#include <locale.h>
#include "input-event-codes.h"
#include <linux/wireless.h>
#include <libudev.h>
#include <pixman.h>
#include <poll.h>
#include <pthread.h>
#include <pulse/pulseaudio.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-util.h>
#include <xkbcommon/xkbregistry.h>

#include "cursor-shape-v1-protocol.h"
#include "menu.h"
#include "defaults.h"
#include "rtconfig.h"
#include "style.h"
#include "tray.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"
#include "xdg-output-unstable-v1-protocol.h"
#include "xdg-shell-protocol.h"

#ifndef MANGOBAR_VERSION
#define MANGOBAR_VERSION "unknown"
#endif

static void print_usage(const char *prog) {
  printf("Usage: %s [options]\n", prog);
  printf("\n");
  printf("A Wayland status bar for mangowm.\n");
  printf("\n");
  printf("Options:\n");
  printf("  -h            Show this help message and exit.\n");
  printf("  -v            Show version information and exit.\n");
  printf("  -c <path>     Use the given configuration file (JSONC).\n");
  printf("  -s <path>     Use the given CSS style file.\n");
}

// Default colors (overridable by style.css)
static const uint32_t active_fg_color_hex = 0x000000FF;
static const uint32_t active_bg_color_hex = 0x8BAA9BFF;
static const uint32_t occupied_fg_color_hex = 0xc3b695FF;
static const uint32_t occupied_bg_color_hex = 0x201B14FF;
static const uint32_t inactive_fg_color_hex = 0xC68A93FF;
static const uint32_t inactive_bg_color_hex = 0x201B14FF;
static const uint32_t urgent_fg_color_hex = 0x201B14FF;
static const uint32_t urgent_bg_color_hex = 0xDBD0C6FF;
static const uint32_t empty_fg_color_hex = 0xC68A93FF;
static const uint32_t empty_bg_color_hex = 0x201B14FF;
static const uint32_t layout_fg_color_hex = 0xC68A93FF;
static const uint32_t layout_bg_color_hex = 0x201B14FF;
static const uint32_t title_fg_color_hex = 0xC68A93FF;
static const uint32_t title_bg_color_hex = 0x201B14FF;
static const uint32_t cpu_fg_color_hex = 0xC68A93FF;
static const uint32_t cpu_bg_color_hex = 0x201B14FF;
static const uint32_t mem_fg_color_hex = 0xC68A93FF;
static const uint32_t mem_bg_color_hex = 0x201B14FF;
static const uint32_t temperature_fg_color_hex = 0x1B1A1AFF;
static const uint32_t temperature_bg_color_hex = 0x89A875FF;
static const uint32_t temperature_alert_bg_color_hex = 0xFB4934FF;
static const uint32_t brightness_fg_color_hex = 0xC68A93FF;
static const uint32_t brightness_bg_color_hex = 0x201B14FF;
static const uint32_t volume_fg_color_hex = 0xC68A93FF;
static const uint32_t volume_bg_color_hex = 0x201B14FF;
static const uint32_t clock_fg_color_hex = 0xC68A93FF;
static const uint32_t clock_bg_color_hex = 0x201B14FF;
static const uint32_t keymode_fg_color_hex = 0xC68A93FF;
static const uint32_t keymode_bg_color_hex = 0x201B14FF;
static const uint32_t keyboardlayout_fg_color_hex = 0xC68A93FF;
static const uint32_t keyboardlayout_bg_color_hex = 0x201B14FF;
static const uint32_t hide_clients_fg_color_hex = 0xC68A93FF;
static const uint32_t hide_clients_bg_color_hex = 0x201B14FF;
static const uint32_t battery_fg_color_hex = 0xC68A93FF;
static const uint32_t battery_bg_color_hex = 0x201B14FF;
static const uint32_t tray_fg_color_hex = 0xFFFFFFFF;
static const uint32_t tray_bg_color_hex = 0x201B14FF;
static const uint32_t overview_fg_color_hex = 0x111012FF;
static const uint32_t overview_bg_color_hex = 0x718b80FF;
static const uint32_t separator_fg_color_hex = 0xC68A93FF;
static const uint32_t separator_bg_color_hex = 0x201B14FF;
static const uint32_t middle_bg_color_hex = 0x201B14FF;
static const uint32_t middle_bg_sel_color_hex = 0x201B14FF;

static bool utf8_codepoint_is_valid(uint32_t codepoint) {
  if (codepoint > 0x10FFFF)
    return false;
  if (codepoint >= 0xD800 && codepoint <= 0xDFFF)
    return false;
  if ((codepoint & 0xFFFE) == 0xFFFE)
    return false;
  if (codepoint >= 0xFDD0 && codepoint <= 0xFDEF)
    return false;
  return true;
}

static uint32_t utf8_decode(uint32_t *state, uint32_t *codep, uint8_t byte) {
  if (*state == 0) {
    if (byte < 0x80) {
      *codep = byte;
      return 0;
    }

    uint32_t remaining;
    if (byte >= 0xC2 && byte <= 0xDF) {
      *codep = byte & 0x1F;
      remaining = 1;
    } else if (byte >= 0xE0 && byte <= 0xEF) {
      *codep = byte & 0x0F;
      remaining = 2;
    } else if (byte >= 0xF0 && byte <= 0xF4) {
      *codep = byte & 0x07;
      remaining = 3;
    } else {
      return 1;
    }
    *state = ((uint32_t)byte << 8) | remaining;
    return 1;
  }

  if ((byte & 0xC0) != 0x80) {
    *state = 0;
    return 1;
  }

  uint32_t first = *state >> 8;
  uint32_t remaining = *state & 0xFF;
  *codep = (*codep << 6) | (byte & 0x3F);
  remaining--;
  if (remaining == 0) {
    *state = 0;
    uint32_t minimum = first >= 0xF0 ? 0x10000 : first >= 0xE0 ? 0x800 : 0x80;
    if (*codep < minimum || !utf8_codepoint_is_valid(*codep))
      return 1;
    return 0;
  }
  *state = (first << 8) | remaining;
  return 1;
}

static void truncate_utf8_string(char *dest, const char *src, size_t dest_size,
                                 int max_chars) {
  if (!src || !dest || dest_size == 0)
    return;
  if (max_chars <= 0) {
    dest[0] = '\0';
    return;
  }
  uint32_t state = 0, codepoint = 0;
  int chars = 0;
  size_t i = 0, last_valid_len = 0;
  while (src[i] && i < dest_size - 4) {
    dest[i] = src[i];
    if (utf8_decode(&state, &codepoint, (uint8_t)src[i]) == 0) {
      chars++;
      last_valid_len = i + 1;
      if (chars == max_chars && src[i + 1] != '\0') {
        strcpy(dest + last_valid_len, "...");
        return;
      }
    }
    i++;
  }
  dest[last_valid_len] = '\0';
}

// ---------- Color helpers ----------
static void hex_to_pixman(uint32_t hex, pixman_color_t *c) {
  c->red = ((hex >> 24) & 0xff) * 0x101;
  c->green = ((hex >> 16) & 0xff) * 0x101;
  c->blue = ((hex >> 8) & 0xff) * 0x101;
  c->alpha = (hex & 0xff) * 0x101;
}

// Convert a straight-alpha pixman_color_t into the premultiplied form
// expected by pixman_image_fill_boxes() and Wayland ARGB8888 buffers.
static pixman_color_t pixman_premultiply(const pixman_color_t *c) {
  return (pixman_color_t){
      .red = (uint16_t)(((uint32_t)c->red * c->alpha + 0x7FFFu) / 0xFFFFu),
      .green = (uint16_t)(((uint32_t)c->green * c->alpha + 0x7FFFu) / 0xFFFFu),
      .blue = (uint16_t)(((uint32_t)c->blue * c->alpha + 0x7FFFu) / 0xFFFFu),
      .alpha = c->alpha,
  };
}

static void pixman_color_to_doubles(const pixman_color_t *c, double *r,
                                    double *g, double *b, double *a) {
  *r = c->red / 65535.0;
  *g = c->green / 65535.0;
  *b = c->blue / 65535.0;
  *a = c->alpha / 65535.0;
}

static void cairo_rounded_rect(cairo_t *cr, double x, double y, double w,
                               double h, double r) {
  if (r > h / 2)
    r = h / 2;
  if (r > w / 2)
    r = w / 2;
  if (r < 0)
    r = 0;
  cairo_new_path(cr);
  cairo_move_to(cr, x + r, y);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI_2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI_2);
  cairo_arc(cr, x + r, y + h - r, r, M_PI_2, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI_2);
  cairo_close_path(cr);
}

// ---------- Module style ----------
typedef struct {
  pixman_color_t fg, bg;
  pixman_color_t gradient_end;
  bool bg_gradient;
  int gradient_dir; // 0=to bottom 1=to top 2=to left 3=to right
  int pad_l, pad_r;
  int margin_l, margin_r;
  int radius; // -1=pill, >=0 explicit radius (0=square)
  int min_width; // minimum module width
  bool center; // center text (tag buttons)
} ModuleStyle;

static void apply_css_resolved(ModuleStyle *ms, Style s);

// Tag states: 0=active 1=occupied 2=urgent 3=empty 4=inactive
// Per-profile module styles and bar geometry. The StyleSheet itself is shared
// across all outputs, but the resolved ModuleStyle values depend on each
// profile's bar_height and custom module set.
typedef struct {
  ModuleStyle st_tags[5];
  ModuleStyle st_tags_hover_scratch;
  Style st_tag_hover_css;
  ModuleStyle st_layout, st_title, st_clock, st_clock_date, st_cpu, st_mem;
  ModuleStyle st_temperature, st_temperature_warning,
      st_temperature_critical;
  ModuleStyle st_network, st_network_connected, st_network_wifi;
  ModuleStyle st_network_ethernet, st_network_disconnected;
  ModuleStyle st_hide_clients, st_battery;
  ModuleStyle st_brightness, st_volume;
  ModuleStyle st_keymode, st_keyboardlayout;
  ModuleStyle st_custom[MANGOBAR_MAX_CUSTOM];
  ModuleStyle st_overview, st_separator, st_tray, st_bar, st_bar_sel;
  int bar_top;         // y offset of the bar body inside the layer surface
  int bar_edge_margin; // transparent margin between bar body and screen edge
  uint32_t bar_h;
  uint32_t bar_left, bar_right;
  char brightness_dev[64];
  bool brightness_dev_init;
  int temperature_c, temperature_milli;
  bool temperature_present;
  bool temperature_resolved;
  char temperature_path[1024];
  MangoConfigProfile *profile;
} ProfileRuntime;

static StyleSheet g_style_sheet;
static cairo_t *bar_bg_cr; // cairo context for module backgrounds
static ProfileRuntime *g_rt; // profile runtime for the bar being drawn
static MangoConfigSet g_config_set;
static ProfileRuntime *g_runtimes; // one per profile, indexed by pointer diff

// ---------- Format helpers ----------
static uint32_t text_metrics(const char *text, int32_t *min_x, int32_t *max_x);

#define LENGTH(x) (sizeof(x) / sizeof((x)[0]))

typedef struct {
  const char *key;
  const char *value;
} FmtArg;

static void format_expand(const char *fmt, const FmtArg *args, size_t nargs,
                          char *out, size_t outsz) {
  size_t o = 0;
  const char *p = fmt ? fmt : "";
  while (*p && o + 1 < outsz) {
    size_t i = 0;
    while (i < nargs && strncmp(p, args[i].key, strlen(args[i].key)) != 0)
      i++;
    if (i == nargs) {
      out[o++] = *p++;
      continue;
    }
    const char *v = args[i].value ? args[i].value : "";
    if (!*v)
      while (o > 0 && out[o - 1] == ' ')
        o--;
    size_t n = strlen(v);
    if (n > outsz - 1 - o)
      n = outsz - 1 - o;
    memcpy(out + o, v, n);
    o += n;
    p += strlen(args[i].key);
  }
  out[o] = '\0';
}

static void format_value_full(const char *fmt, const char *value,
                              const char *load, const char *icon, char *out,
                              size_t outsz) {
  if (!fmt || !*fmt) {
    snprintf(out, outsz, "%s", value ? value : "");
    return;
  }
  const FmtArg args[] = {{"{}", value},
                         {"{percent}", value},
                         {"{load}", load ? load : value},
                         {"{usage}", value},
                         {"{volume}", value},
                         {"{title}", value},
                         {"{layout}", value},
                         {"{ifname}", value},
                         {"{icon}", icon}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

static void format_value(const char *fmt, const char *value, const char *icon,
                         char *out, size_t outsz) {
  format_value_full(fmt, value, NULL, icon, out, outsz);
}

static void format_int(const char *fmt, int value, const char *icon, char *out,
                       size_t outsz) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%d", value);
  format_value(fmt, tmp, icon, out, outsz);
}

static void format_memory_value(double value, char *out, size_t outsz) {
  snprintf(out, outsz, "%.2f", value);
  char *end = out + strlen(out);
  while (end > out && end[-1] == '0')
    end--;
  if (end > out && end[-1] == '.')
    end--;
  *end = '\0';
}

static bool memory_value_spec_valid(const char *spec, size_t len) {
  if (len > 16)
    return false;
  size_t i = 0;
  int digits = 0;
  while (i < len && strchr("+-# 0", spec[i]))
    i++;
  while (i < len && isdigit((unsigned char)spec[i])) {
    if (++digits > 3)
      return false;
    i++;
  }
  if (i < len && spec[i] == '.') {
    i++;
    digits = 0;
    while (i < len && isdigit((unsigned char)spec[i])) {
      if (++digits > 3)
        return false;
      i++;
    }
    if (digits == 0)
      return false;
  }
  return i + 1 == len && i < len && strchr("fFeEgG", spec[i]);
}

static void format_memory_value_spec(const char *spec, size_t spec_len,
                                     double value, char *out, size_t outsz) {
  if (spec_len == 0) {
    format_memory_value(value, out, outsz);
    return;
  }
  char printf_spec[40];
  printf_spec[0] = '%';
  memcpy(printf_spec + 1, spec, spec_len);
  printf_spec[spec_len + 1] = '\0';
  snprintf(out, outsz, printf_spec, value);
}

static double memory_unit_divisor(const char *unit) {
  if (strcmp(unit, "B") == 0)
    return 1.0;
  if (strcmp(unit, "kB") == 0)
    return 1000.0;
  if (strcmp(unit, "kiB") == 0)
    return 1024.0;
  if (strcmp(unit, "MB") == 0)
    return 1000000.0;
  if (strcmp(unit, "MiB") == 0)
    return 1024.0 * 1024.0;
  if (strcmp(unit, "GB") == 0)
    return 1000000000.0;
  if (strcmp(unit, "GiB") == 0)
    return 1024.0 * 1024.0 * 1024.0;
  if (strcmp(unit, "TB") == 0)
    return 1000000000000.0;
  if (strcmp(unit, "TiB") == 0)
    return 1024.0 * 1024.0 * 1024.0 * 1024.0;
  return 1024.0 * 1024.0 * 1024.0;
}

static void format_memory(const char *fmt, int percent, uint64_t used_bytes,
                          uint64_t total_bytes, uint64_t avail_bytes,
                          const char *unit, char *out, size_t outsz) {
  if (!out || outsz == 0)
    return;
  double divisor = memory_unit_divisor(unit);
  size_t o = 0;
  const char *p = fmt ? fmt : "";
  while (*p && o + 1 < outsz) {
    if (*p != '{') {
      out[o++] = *p++;
      continue;
    }

    const char *start = p + 1;
    const char *end = strchr(start, '}');
    if (!end) {
      out[o++] = *p++;
      continue;
    }
    size_t key_len = strcspn(start, ":}");
    const char *spec = NULL;
    size_t spec_len = 0;
    if (start + key_len < end && start[key_len] == ':') {
      spec = start + key_len + 1;
      spec_len = (size_t)(end - spec);
    }

    char value[128];
    const char *replacement = value;
    bool matched = true;
    bool percent_placeholder =
        key_len == 0 ||
        (key_len == 7 && strncmp(start, "percent", key_len) == 0) ||
        (key_len == 5 && strncmp(start, "usage", key_len) == 0) ||
        (key_len == 4 && strncmp(start, "load", key_len) == 0) ||
        (key_len == 6 && strncmp(start, "volume", key_len) == 0) ||
        (key_len == 5 && strncmp(start, "title", key_len) == 0) ||
        (key_len == 6 && strncmp(start, "layout", key_len) == 0) ||
        (key_len == 6 && strncmp(start, "ifname", key_len) == 0);
    if (percent_placeholder && spec_len == 0) {
      snprintf(value, sizeof(value), "%d", percent);
    } else if (key_len == 4 && strncmp(start, "icon", key_len) == 0 &&
               spec_len == 0) {
      replacement = "";
    } else {
      double value_bytes = 0;
      if (key_len == 4 && strncmp(start, "used", 4) == 0)
        value_bytes = (double)used_bytes;
      else if (key_len == 5 && strncmp(start, "total", 5) == 0)
        value_bytes = (double)total_bytes;
      else if (key_len == 5 && strncmp(start, "avail", 5) == 0)
        value_bytes = (double)avail_bytes;
      else
        matched = false;
      if (matched)
        value_bytes /= divisor;
      if (matched && spec &&
          !memory_value_spec_valid(spec, spec_len))
        matched = false;
      if (matched)
        format_memory_value_spec(spec ? spec : "", spec_len, value_bytes,
                                 value, sizeof(value));
    }

    if (!matched) {
      out[o++] = *p++;
      continue;
    }
    size_t value_len = strlen(replacement);
    if (value_len == 0)
      while (o > 0 && out[o - 1] == ' ')
        o--;
    if (value_len > outsz - 1 - o)
      value_len = outsz - 1 - o;
    memcpy(out + o, replacement, value_len);
    o += value_len;
    p = end + 1;
  }
  out[o] = '\0';
}

static void format_temperature(const char *fmt, int celsius, int fahrenheit,
                               int kelvin, const char *icon, char *out,
                               size_t outsz) {
  char c[16], f[16], k[16];
  snprintf(c, sizeof(c), "%d", celsius);
  snprintf(f, sizeof(f), "%d", fahrenheit);
  snprintf(k, sizeof(k), "%d", kelvin);
  // Keep the long replacement names before "{}" and "{icon}".
  const FmtArg args[] = {{"{temperatureC}", c}, {"{temperatureF}", f},
                         {"{temperatureK}", k}, {"{}", c},
                         {"{icon}", icon}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Battery format: {percent}, {icon}, {status} and {ac} (plug icon)
static void format_battery(const char *fmt, int percent, const char *status,
                           const char *icon, const char *ac, char *out,
                           size_t outsz) {
  char pct[16];
  snprintf(pct, sizeof(pct), "%d", percent);
  const FmtArg args[] = {{"{}", pct},
                         {"{percent}", pct},
                         {"{icon}", icon},
                         {"{status}", status},
                         {"{ac}", ac}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick an icon from a level array based on percent (0..100)
static const char *level_icon(const char icons[][16], int count, int pct) {
  if (count <= 0)
    return "";
  int idx = pct * count / 101;
  if (idx >= count)
    idx = count - 1;
  if (idx < 0)
    idx = 0;
  return icons[idx];
}

// Temperature icons range from coolest to hottest. The critical threshold is
// used as the upper end when configured, matching Waybar's behavior.
static const char *temperature_icon(const char icons[][16], int count,
                                    int celsius, int critical_threshold) {
  if (count <= 0)
    return "";
  int max = critical_threshold > 0 ? critical_threshold : 100;
  int divisor = max / count;
  if (divisor < 1)
    divisor = 1;
  int idx = celsius / divisor;
  if (idx < 0)
    idx = 0;
  if (idx >= count)
    idx = count - 1;
  return icons[idx];
}

static int temperature_fahrenheit(int milli_celsius) {
  return (int)lround(milli_celsius / 1000.0 * 1.8 + 32.0);
}

static int temperature_kelvin(int milli_celsius) {
  return (int)lround(milli_celsius / 1000.0 + 273.15);
}

// Volume format: {volume}/{percent}/{icon} plus {bt} (bluetooth sink)
static void format_volume(const char *fmt, int pct, const char *icon,
                          const char *bt, char *out, size_t outsz) {
  char p[16];
  snprintf(p, sizeof(p), "%d", pct);
  const FmtArg args[] = {{"{}", p},
                         {"{volume}", p},
                         {"{percent}", p},
                         {"{icon}", icon},
                         {"{bluetooth}", bt},
                         {"{bt}", bt}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Speed units: KB/s under 1MB/s, otherwise MB/s
static void format_speed(double kbps, char *out, size_t outsz) {
  if (kbps >= 1024.0)
    snprintf(out, outsz, "%.1fMB/s", kbps / 1024.0);
  else
    snprintf(out, outsz, "%.0fKB/s", kbps);
}

// Expand a network format. {ifname}/{} carry the interface name, {ipaddr}/{ip}
// the interface's IPv4 address, {ssid} the wireless SSID, {signal} the strength
// icon and {strength} the strength percent, {status} is
// "connected"/"disconnected", {type} is "wifi"/"ethernet" (empty otherwise),
// {icon} is the interface icon and {down}/{up} are the speed-mode values.
static void format_network(const char *fmt, const char *ifname,
                           const char *ipaddr, const char *ssid,
                           const char *signal, const char *strength,
                           const char *down, const char *up, const char *status,
                           const char *type, const char *icon, char *out,
                           size_t outsz) {
  const FmtArg args[] = {
      // Longer keys first: format_expand matches by prefix.
      {"{signal-percent}", strength}, {"{}", ifname},
      {"{ifname}", ifname},           {"{ssid}", ssid},
      {"{essid}", ssid},              {"{ipaddr}", ipaddr},
      {"{ip}", ipaddr},               {"{signal}", signal},
      {"{strength}", strength},       {"{percent}", ifname},
      {"{usage}", ifname},            {"{volume}", ifname},
      {"{load}", ifname},             {"{down}", down},
      {"{up}", up},                   {"{status}", status},
      {"{type}", type},               {"{icon}", icon},
  };
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

// Pick the module icon for the current link state.
static const char *network_icon(const char *wifi, const char *ethernet,
                                const char *disconnected, bool up, int kind) {
  if (!up)
    return disconnected;
  if (kind == 2)
    return wifi;
  if (kind == 1)
    return ethernet;
  return "";
}

// Map a dBm reading to a phone-like strength: -90 dBm and below is 0%, -70 dBm
// and above is 100%, linear in between. This matches how phones show Wi-Fi
// bars, so a "good" -70 dBm link already reports full strength.
static int signal_percent(int dbm) {
  int p = (dbm + 90) * 100 / 20;
  if (p < 0)
    p = 0;
  if (p > 100)
    p = 100;
  return p;
}

// ---------- Bar ----------
#define MAX_HOTSPOTS 256
#define MAX_TRAY_HOTSPOTS 16

typedef struct {
  char module[64];
  int tag; // -1 = not a tag
  uint32_t x1, x2; // logical coords
} Hotspot;

typedef struct {
  MangobarTrayItem *item;
  uint32_t x1, x2; // logical coords
} TrayHotspot;

#define MAX_MODULE_ENTRIES 128
#define MANGOBAR_BUF_POOL 2
#define BAR_MAX_SLOTS (MAX_MODULE_ENTRIES * 3)

#define BAR_MAX_DIRTY 8
typedef struct {
  int n;
  int x0[BAR_MAX_DIRTY], y0[BAR_MAX_DIRTY];
  int x1[BAR_MAX_DIRTY], y1[BAR_MAX_DIRTY];
} DirtyList;

static bool rect_overlap(int ax0, int ay0, int ax1, int ay1, int bx0, int by0,
                         int bx1, int by1) {
  return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1;
}

static void dirty_add(DirtyList *d, int x0, int y0, int x1, int y1) {
  if (x1 <= x0 || y1 <= y0)
    return;
  if (d->n >= BAR_MAX_DIRTY) {
    for (int i = 0; i < d->n; i++) {
      if (d->x0[i] < x0)
        x0 = d->x0[i];
      if (d->y0[i] < y0)
        y0 = d->y0[i];
      if (d->x1[i] > x1)
        x1 = d->x1[i];
      if (d->y1[i] > y1)
        y1 = d->y1[i];
    }
    d->n = 1;
    d->x0[0] = x0;
    d->y0[0] = y0;
    d->x1[0] = x1;
    d->y1[0] = y1;
    return;
  }
  d->x0[d->n] = x0;
  d->y0[d->n] = y0;
  d->x1[d->n] = x1;
  d->y1[d->n] = y1;
  d->n++;
  bool merged = true;
  while (merged) {
    merged = false;
    for (int i = 0; i < d->n && !merged; i++) {
      for (int j = i + 1; j < d->n && !merged; j++) {
        if (!rect_overlap(d->x0[i], d->y0[i], d->x1[i], d->y1[i], d->x0[j],
                          d->y0[j], d->x1[j], d->y1[j]))
          continue;
        if (d->x0[j] < d->x0[i])
          d->x0[i] = d->x0[j];
        if (d->y0[j] < d->y0[i])
          d->y0[i] = d->y0[j];
        if (d->x1[j] > d->x1[i])
          d->x1[i] = d->x1[j];
        if (d->y1[j] > d->y1[i])
          d->y1[i] = d->y1[j];
        int last = d->n - 1;
        d->x0[j] = d->x0[last];
        d->y0[j] = d->y0[last];
        d->x1[j] = d->x1[last];
        d->y1[j] = d->y1[last];
        d->n--;
        merged = true;
      }
    }
  }
}

typedef struct {
  char ident[80];
  char key[160];
  uint32_t x0, y0, x1, y1;
  pixman_image_t *raster;
} BarSlot;

typedef struct {
  struct Bar *bar;
  int idx;
} BarBufTag;

typedef struct {
  char full[64];
  char short_name[16];
  char variant[64];
  char short_description[16];
} KeyboardLayoutInfo;

typedef struct Bar {
  struct wl_output *wl_output;
  struct wl_surface *wl_surface;
  struct zwlr_layer_surface_v1 *layer_surface;
  struct zxdg_output_v1 *xdg_output;
  uint32_t registry_name;
  char *name;
  int out_x, out_y; // output position in global coords
  int out_w, out_h; // output logical size
  bool configured;
  int scale;          // effective buffer scale for this output
  int wl_scale;       // physical scale factor reported by wl_output.scale
  uint32_t logical_w, logical_h; // logical surface size
  int tag_count;      // max tag number reported by the WM for this output
  uint32_t width, height;
  uint32_t stride, bufsize;
  uint32_t mtags, ctags, urg, sel;
  uint32_t atags;
  char layout[32];
  char title[256];
  char appid[128];
  char keymode[32];
  KeyboardLayoutInfo kb_layout;
  int cpu_pct, mem_pct;
  uint64_t mem_used_bytes, mem_total_bytes, mem_avail_bytes;
  double cpu_load;
  int hideclients;
  int hover_tag; // hovered tag index, -1 = none
  int battery_pct[MANGOBAR_MAX_BATTERIES];
  bool battery_present[MANGOBAR_MAX_BATTERIES];
  bool battery_on_ac[MANGOBAR_MAX_BATTERIES];
  char battery_status[MANGOBAR_MAX_BATTERIES][16];
  bool volume_bt;
  int brightness_pct, volume_pct;
  bool volume_muted;
  char time_str[16];
  uint8_t alt_on[MANGOBAR_MAX_ALTS];
  char net_ifname[64];
  char net_ssid[64]; // wireless SSID (empty for wired / disconnected)
  char net_ipaddr[64]; // IPv4 address of the active interface (empty if none)
  bool net_up;   // an active interface with a carrier is present
  int net_kind;  // 0 = unknown, 1 = ethernet, 2 = wifi
  int net_dbm;           // smoothed wireless signal level in dBm
  bool net_signal_valid; // whether net_dbm holds a reading
  double net_rx_kbps, net_tx_kbps;
  bool redraw;
  bool overview_mode; // true when active_tags == [0]
  MangoConfigProfile *profile; // matched profile (NULL when disabled/unmatched)
  ProfileRuntime *rt;          // profile runtime (NULL before surface creation)
  bool active;                 // layer surface created for this output
  Hotspot hotspots[MAX_HOTSPOTS];
  int hotspot_count;
  TrayHotspot tray_hotspots[MAX_TRAY_HOTSPOTS];
  int tray_hotspot_count;
  pixman_image_t *cache;
  pixman_image_t *w_fg, *w_mask, *w_bg;
  uint32_t cache_w, cache_h;
  bool paint_all;
  bool commit_pending;
  BarSlot slots[BAR_MAX_SLOTS];
  int slot_n;
  bool mid_painted;
  int mid_x0, mid_x1;
  uint64_t mid_key;
  DirtyList dirty;
  struct wl_buffer *buf[MANGOBAR_BUF_POOL];
  void *buf_data[MANGOBAR_BUF_POOL];
  size_t buf_size[MANGOBAR_BUF_POOL];
  bool buf_busy[MANGOBAR_BUF_POOL];
  int buf_next;
  BarBufTag buf_tag[MANGOBAR_BUF_POOL];
  struct wl_list link;
} Bar;

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *xdg_wm_base;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zxdg_output_manager_v1 *output_manager;
static struct wl_list bar_list;
static struct fcft_font *font;
static struct fcft_font *g_draw_font; // scale-adjusted font for drawing
static uint32_t g_draw_scale = 1;
static char g_font_base[256]; // fallback config font string used for scaling
static bool g_font_from_css;  // true when loaded from CSS font-family list
static struct fcft_font *g_font_scale_cache[8];
static bool running = true;

static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_touch *touch;
static struct wp_cursor_shape_manager_v1 *cursor_shape_manager;
static struct wp_cursor_shape_device_v1 *cursor_shape_device;
static Bar *pointer_bar;
static double pointer_x, pointer_y;
static int axis_steps[2];
static wl_fixed_t axis_value[2];
// Smooth pointer-axis motion is reported in small fractional values. Keep the
// unconsumed distance per axis so it can cross the threshold in a later frame.
static double axis_smooth_remainder[2];
static bool frame_has_axis;            // axis events arrived since last frame
static uint8_t axis_stop_mask;         // axes that reported gesture end
static bool sys_refresh; // force immediate system info refresh

static struct rxkb_context *kb_layout_registry;
static bool kb_layout_registry_ready;

static void cursor_shape_device_create(void);
static void cursor_shape_device_destroy(void);

static void format_keyboardlayout(const char *fmt,
                                  const KeyboardLayoutInfo *layout, char *out,
                                  size_t outsz) {
  if (!fmt || !*fmt) {
    snprintf(out, outsz, "%s", layout->full);
    return;
  }
  const FmtArg args[] = {{"{}", layout->full},
                         {"{long}", layout->full},
                         {"{short}", layout->short_name},
                         {"{shortDescription}", layout->short_description},
                         {"{variant}", layout->variant}};
  format_expand(fmt, args, LENGTH(args), out, outsz);
}

static bool keyboard_layout_registry_init(void) {
  if (kb_layout_registry_ready)
    return kb_layout_registry != NULL;
  kb_layout_registry_ready = true;
  kb_layout_registry = rxkb_context_new(RXKB_CONTEXT_LOAD_EXOTIC_RULES);
  if (!kb_layout_registry)
    return false;
  if (!rxkb_context_parse_default_ruleset(kb_layout_registry)) {
    rxkb_context_unref(kb_layout_registry);
    kb_layout_registry = NULL;
    return false;
  }
  return true;
}

static void keyboard_layout_fallback(KeyboardLayoutInfo *layout) {
  const char *start = strchr(layout->full, '(');
  const char *end = start ? strchr(start, ')') : NULL;
  if (start && end && end > start) {
    start++;
    const char *comma = memchr(start, ',', end - start);
    if (comma)
      end = comma;
    while (start < end && isspace((unsigned char)*start))
      start++;
    while (end > start && isspace((unsigned char)end[-1]))
      end--;
  } else {
    start = layout->full;
    end = start + strnlen(start, 2);
  }
  size_t len = (size_t)(end - start);
  if (len >= sizeof(layout->short_name))
    len = sizeof(layout->short_name) - 1;
  for (size_t i = 0; i < len; i++)
    layout->short_name[i] = (char)tolower((unsigned char)start[i]);
  layout->short_name[len] = '\0';
  if (!layout->short_description[0])
    snprintf(layout->short_description, sizeof(layout->short_description),
             "%s", layout->short_name);
}

static void keyboard_layout_update(KeyboardLayoutInfo *layout,
                                   const char *full_name) {
  memset(layout, 0, sizeof(*layout));
  snprintf(layout->full, sizeof(layout->full), "%s",
           full_name ? full_name : "");
  if (keyboard_layout_registry_init()) {
    for (struct rxkb_layout *item = rxkb_layout_first(kb_layout_registry);
         item; item = rxkb_layout_next(item)) {
      const char *description = rxkb_layout_get_description(item);
      if (!description || strcmp(description, layout->full) != 0)
        continue;
      const char *short_name = rxkb_layout_get_name(item);
      const char *variant = rxkb_layout_get_variant(item);
      const char *brief = rxkb_layout_get_brief(item);
      snprintf(layout->short_name, sizeof(layout->short_name), "%s",
               short_name ? short_name : "");
      snprintf(layout->variant, sizeof(layout->variant), "%s",
               variant ? variant : "");
      snprintf(layout->short_description,
               sizeof(layout->short_description), "%s",
               brief && *brief ? brief : layout->short_name);
      break;
    }
  }
  if (!layout->short_name[0])
    keyboard_layout_fallback(layout);
}

typedef enum {
  TOUCH_TARGET_NONE,
  TOUCH_TARGET_BAR,
  TOUCH_TARGET_MENU,
  TOUCH_TARGET_SUBMENU,
} TouchTarget;

typedef struct {
  bool active;
  int32_t id;
  uint32_t serial;
  struct wl_surface *surface;
  Bar *bar;
  TouchTarget target;
  double down_x, down_y;
  double last_x, last_y;
  bool dismiss_menu;
  bool moved;
} TouchState;

static TouchState touch_state;

static void touch_state_reset(void) {
  memset(&touch_state, 0, sizeof(touch_state));
}

// Persistent PulseAudio context: volume changes arrive via subscription
static pa_mainloop *pa_ml;
static pa_context *pa_ctx;
static atomic_int pa_pct = -1;
static atomic_int pa_muted = -1;
static atomic_int pa_sink_bt;
static atomic_int pa_source_bt;
static atomic_bool pa_dirty;
static int pulse_event_fd = -1;
static pthread_t pulse_thread;
static atomic_bool pa_running;

typedef struct {
  int direction; // +1 = up, -1 = down
  double step;
  double max_pct;
} PulseScrollRequest;

#define PULSE_SCROLL_QUEUE_MAX 64
static PulseScrollRequest pulse_scroll_queue[PULSE_SCROLL_QUEUE_MAX];
static int pulse_scroll_head;
static int pulse_scroll_tail;
static pthread_mutex_t pulse_scroll_mutex = PTHREAD_MUTEX_INITIALIZER;

// The PulseAudio callback and queue consumers both run on pulse_thread.
static pa_cvolume pulse_sink_volume;
static uint32_t pulse_sink_index;
static bool pulse_sink_volume_valid;

// udev backlight monitor: external brightness changes
static struct udev *g_udev;
static struct udev_monitor *g_udev_mon;
static int g_udev_fd = -1;
static bool brightness_dirty;

// Custom module realtime-signal triggers (SIGRTMIN+N, like Waybar's custom
// module "signal" option). The handler only sets flags and pokes an eventfd;
// the event loop wakes up and re-runs the affected modules.
static volatile sig_atomic_t
    custom_signal_dirty[MANGOBAR_MAX_CONFIGS][MANGOBAR_MAX_CUSTOM];
static struct {
  int signo;
  int pi; // profile index
  int ci; // custom index within the profile
} custom_signal_map[MANGOBAR_MAX_CONFIGS * MANGOBAR_MAX_CUSTOM];
static int custom_signal_count;
static int signal_fd = -1;

static const struct wl_pointer_listener pointer_listener;
static const struct wl_touch_listener touch_listener;

static MangobarTray *tray;

static int ipc_fd = -1;
static char ipc_buf[65536];
static size_t ipc_buf_len = 0;

// IPC debug log: enabled with MANGOBAR_LOG_IPC=1
#define IPC_LOG(...)                                                           \
  do {                                                                         \
    if (getenv("MANGOBAR_LOG_IPC")) {                                          \
      struct timespec ts;                                                      \
      clock_gettime(CLOCK_MONOTONIC, &ts);                                     \
      fprintf(stderr, "[%ld.%03ld] ", (long)ts.tv_sec,                        \
              ts.tv_nsec / 1000000);                                           \
      fprintf(stderr, __VA_ARGS__);                                            \
    }                                                                          \
  } while (0)

// ========== Wayland buffers ==========
static void wl_buffer_release(void *data, struct wl_buffer *wl_buffer) {
  static unsigned long released;
  IPC_LOG("[buf] release #%lu\n", ++released);
  wl_buffer_destroy(wl_buffer);
}
static const struct wl_buffer_listener wl_buffer_listener = {
    .release = wl_buffer_release,
};

static int allocate_shm_file(size_t size) {
  int fd = memfd_create("mangobar", MFD_CLOEXEC);
  if (fd < 0)
    return -1;
  if (ftruncate(fd, size) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}

// ========== Text drawing ==========
static bool is_pua_icon(uint32_t cp) {
  // Exclude Powerline separators/symbols (U+E0A0..U+E0D7) so seamless
  // powerline transitions keep their font-authored advance.
  if (cp >= 0xE0A0u && cp <= 0xE0D7u)
    return false;
  return (cp >= 0xE000u && cp <= 0xF8FFu) ||
         (cp >= 0xF0000u && cp <= 0xFFFFDu) ||
         (cp >= 0x100000u && cp <= 0x10FFFDu);
}

// Monospace Nerd Fonts often give wide Private Use Area icon glyphs a single-cell
// advance.x narrower than their rendered bitmap, causing icons to overlap
// following text (especially next to proportional spaces). Clamp advance up to
// the glyph's right ink edge for PUA icons.
static int32_t glyph_advance_px(uint32_t cp, const struct fcft_glyph *g) {
  int32_t adv = g->advance.x;
  if (is_pua_icon(cp)) {
    int32_t right = g->x + (int32_t)g->width;
    if (right > adv)
      adv = right;
  }
  return adv;
}

// Measure rendered text width and bounds (incl. glyph bearings) in px
static uint32_t text_metrics_font(const struct fcft_font *f, const char *text,
                                  int32_t *min_x, int32_t *max_x) {
  int32_t mn = INT32_MAX, mx = INT32_MIN;
  int32_t pen = 0;
  uint32_t state = 0, codepoint = 0, last_cp = 0;
  for (const char *p = text; *p; p++) {
    if (utf8_decode(&state, &codepoint, (uint8_t)*p))
      continue;
    const struct fcft_glyph *g =
        fcft_rasterize_char_utf32((struct fcft_font *)f, codepoint,
                                  FCFT_SUBPIXEL_NONE);
    if (!g)
      continue;
    long kern = 0;
    if (last_cp)
      fcft_kerning((struct fcft_font *)f, last_cp, codepoint, &kern, NULL);
    pen += (int32_t)kern;
    int32_t gx = pen + g->x;
    if (gx < mn)
      mn = gx;
    int32_t gx2 = gx + g->width;
    if (gx2 > mx)
      mx = gx2;
    pen += glyph_advance_px(codepoint, g);
    last_cp = codepoint;
  }
  if (min_x)
    *min_x = mn == INT32_MAX ? 0 : mn;
  if (max_x)
    *max_x = mx == INT32_MIN ? 0 : mx;
  return mn == INT32_MAX ? 0 : (uint32_t)(mx - mn);
}

static uint32_t text_metrics(const char *text, int32_t *min_x, int32_t *max_x) {
  return text_metrics_font(font, text, min_x, max_x);
}

static struct fcft_font *load_css_font(int scale) {
  char specs[MANGOBAR_MAX_FONT_FAMILIES][256];
  int n = style_font_specs(&g_style_sheet, scale, specs,
                           MANGOBAR_MAX_FONT_FAMILIES);
  if (n <= 0)
    return NULL;
  const char *ptrs[MANGOBAR_MAX_FONT_FAMILIES];
  for (int i = 0; i < n; i++)
    ptrs[i] = specs[i];
  return fcft_from_name((size_t)n, ptrs, NULL);
}

// Create or fetch a font sized for `scale` (HiDPI rendering).
static struct fcft_font *font_for_scale(int scale) {
  if (scale <= 1)
    return font;
  if (scale > 7)
    scale = 7;
  if (g_font_scale_cache[scale])
    return g_font_scale_cache[scale];
  struct fcft_font *f = NULL;
  if (g_font_from_css) {
    f = load_css_font(scale);
  } else {
    const char *sp = strstr(g_font_base, ":size=");
    if (sp && g_font_base[0]) {
      int logical = atoi(sp + 6);
      if (logical > 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%.*s:size=%d", (int)(sp - g_font_base),
                 g_font_base, logical * scale);
        f = fcft_from_name(1, (const char *[]){buf}, NULL);
      }
    }
  }
  g_font_scale_cache[scale] = f ? f : font;
  return g_font_scale_cache[scale];
}

static void font_scale_cache_destroy(void) {
  for (int i = 0; i < 8; i++) {
    if (g_font_scale_cache[i] && g_font_scale_cache[i] != font)
      fcft_destroy(g_font_scale_cache[i]);
    g_font_scale_cache[i] = NULL;
  }
}

static uint32_t draw_text(const char *text, uint32_t x, uint32_t y,
                          pixman_image_t *fg, pixman_image_t *fg_mask,
                          pixman_image_t *bg, pixman_color_t *fg_color,
                          pixman_color_t *bg_color, uint32_t max_x,
                          uint32_t buf_h) {
  if (!text || !*text || x >= max_x)
    return x;
  uint32_t scale = g_draw_scale > 0 ? g_draw_scale : 1;
  struct fcft_font *df = g_draw_font ? g_draw_font : font;
  uint32_t dx = x * scale;
  uint32_t dy = y * scale;
  uint32_t dmax = max_x * scale;
  uint32_t dbuf = buf_h * scale;
  int32_t y0 = g_rt ? g_rt->bar_top * (int32_t)scale : 0;
  pixman_color_t fg_pre =
      fg_color ? pixman_premultiply(fg_color) : (pixman_color_t){0};
  pixman_color_t bg_pre =
      bg_color ? pixman_premultiply(bg_color) : (pixman_color_t){0};
  // x is the glyph-box left; pen starts minus the first glyph's left bearing
  int32_t mn = 0;
  text_metrics_font(df, text, &mn, NULL);
  int32_t pen = (int32_t)dx - mn;
  uint32_t state = 0, codepoint = 0, last_cp = 0;
  for (const char *p = text; *p; p++) {
    if (utf8_decode(&state, &codepoint, (uint8_t)*p))
      continue;
    const struct fcft_glyph *g =
        fcft_rasterize_char_utf32(df, codepoint, FCFT_SUBPIXEL_NONE);
    if (!g)
      continue;
    long kern = 0;
    if (last_cp)
      fcft_kerning(df, last_cp, codepoint, &kern, NULL);
    pen += (int32_t)kern;
    int32_t gx = pen + g->x;
    int32_t gx2 = gx + g->width;
    if (gx >= (int32_t)dmax)
      break;
    last_cp = codepoint;

    if (fg && fg_color) {
      if (pixman_image_get_format(g->pix) == PIXMAN_a8r8g8b8) {
        pixman_image_composite32(PIXMAN_OP_OVER, g->pix, NULL, fg, 0, 0, 0, 0,
                                 gx, (int32_t)dy - g->y, g->width, g->height);
      } else {
        pixman_image_fill_boxes(
            PIXMAN_OP_OVER, fg, &fg_pre, 1,
            &(pixman_box32_t){.x1 = gx, .x2 = gx2, .y1 = y0,
                              .y2 = y0 + (int32_t)dbuf});
      }
      pixman_image_t *mask = pixman_image_create_solid_fill(
          &(pixman_color_t){0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF});
      pixman_image_composite32(PIXMAN_OP_OVER, g->pix, mask, fg_mask, 0, 0, 0,
                               0, gx, (int32_t)dy - g->y, g->width, g->height);
      pixman_image_unref(mask);
    }
    if (bg && bg_color)
      pixman_image_fill_boxes(
          PIXMAN_OP_OVER, bg, &bg_pre, 1,
          &(pixman_box32_t){.x1 = gx, .x2 = gx2, .y1 = y0,
                            .y2 = y0 + (int32_t)dbuf});
    pen += glyph_advance_px(codepoint, g);
  }
  return (uint32_t)(pen - mn);
}

// ---------- Hotspots ----------
static void record_hotspot(Bar *bar, const char *module, int tag, uint32_t x1,
                           uint32_t x2) {
  if (bar->hotspot_count >= MAX_HOTSPOTS)
    return;
  Hotspot *h = &bar->hotspots[bar->hotspot_count++];
  snprintf(h->module, sizeof(h->module), "%s", module ? module : "");
  h->tag = tag;
  h->x1 = x1;
  h->x2 = x2;
}

static void record_tray_hotspot(Bar *bar, MangobarTrayItem *item, uint32_t x1,
                                uint32_t x2) {
  if (bar->tray_hotspot_count >= MAX_TRAY_HOTSPOTS)
    return;
  bar->tray_hotspots[bar->tray_hotspot_count++] =
      (TrayHotspot){item, x1, x2};
}

typedef struct {
  uint32_t x0;
  uint32_t x1;
  uint32_t x2;
  uint32_t end;
  uint32_t paint;
} EntryGeom;

static int module_radius(const ModuleStyle *st, uint32_t h) {
  int r = st->radius;
  if (st->radius < 0)
    r = (int)h / 2;
  if (r > (int)h / 2)
    r = (int)h / 2;
  return r;
}

static EntryGeom layout_module(Bar *bar, const char *module, int tag,
                               const char *text, const ModuleStyle *st,
                               uint32_t x, uint32_t buf_h, uint32_t group_max) {
  EntryGeom g = {.x0 = x, .x1 = x, .x2 = x, .end = x, .paint = x};
  if (!text || !*text)
    return g;
  int32_t mn = 0, mx = 0;
  uint32_t tw = text_metrics(text, &mn, &mx);
  uint32_t body = tw + st->pad_l + st->pad_r;
  uint32_t mw = body + st->margin_l + st->margin_r;
  if ((int)mw < st->min_width) {
    mw = (uint32_t)st->min_width;
    body = mw - st->margin_l - st->margin_r;
  }
  g.x0 = x;
  g.x1 = x + st->margin_l;
  g.x2 = g.x1 + body;
  if (g.x2 > group_max)
    g.x2 = group_max;
  g.paint = g.x2 > g.x1 ? g.x2 : g.x1;
  g.end = x + mw;
  if (g.end > group_max)
    g.end = group_max;
  record_hotspot(bar, module, tag, g.x0, g.end);
  return g;
}

static void paint_module(Bar *bar, const char *module, int tag,
                         const char *text, ModuleStyle *st, const EntryGeom *g,
                         uint32_t y, pixman_image_t *fg,
                         pixman_image_t *fg_mask, pixman_image_t *bg,
                         uint32_t buf_h) {
  if (!text || !*text)
    return;
  int32_t mn = 0, mx = 0;
  uint32_t tw = text_metrics(text, &mn, &mx);
  uint32_t x1 = g->x1;
  uint32_t x2 = g->x2;
  uint32_t max_x = g->x2;
  if (x2 > x1) {
    int rad = module_radius(st, buf_h);
    // Rounded background
    if (bar_bg_cr) {
      cairo_pattern_t *pat = NULL;
      if (st->bg_gradient) {
        double x1d = (double)x1, y1d = (double)g_rt->bar_top;
        double x2d = (double)x2, y2d = (double)(g_rt->bar_top + buf_h);
        if (st->gradient_dir == 1) { // to top: vertical, bottom -> top
          x2d = x1d;
          y1d = (double)(g_rt->bar_top + buf_h);
          y2d = (double)g_rt->bar_top;
        } else if (st->gradient_dir == 2) { // to left: horizontal, right -> left
          y2d = y1d;
          x1d = (double)x2;
          x2d = (double)x1;
        } else if (st->gradient_dir == 3) { // to right: horizontal, left -> right
          y2d = y1d;
        } else { // to bottom (default): vertical, top -> bottom
          x2d = x1d;
        }
        double r0, g0, b0, a0, r1, g1, b1, a1;
        pixman_color_to_doubles(&st->bg, &r0, &g0, &b0, &a0);
        pixman_color_to_doubles(&st->gradient_end, &r1, &g1, &b1, &a1);
        pat = cairo_pattern_create_linear(x1d, y1d, x2d, y2d);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, r0, g0, b0, a0);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, r1, g1, b1, a1);
        cairo_set_source(bar_bg_cr, pat);
      } else {
        double r, g, b, a;
        pixman_color_to_doubles(&st->bg, &r, &g, &b, &a);
        cairo_set_source_rgba(bar_bg_cr, r, g, b, a);
      }
      cairo_rounded_rect(bar_bg_cr, x1, g_rt->bar_top, (double)(x2 - x1),
                                (double)buf_h, rad);
      cairo_fill(bar_bg_cr);
      if (pat)
        cairo_pattern_destroy(pat);
    } else {
      uint32_t s = g_draw_scale > 0 ? g_draw_scale : 1;
      pixman_color_t bg_pre = pixman_premultiply(&st->bg);
      pixman_image_fill_boxes(
          PIXMAN_OP_OVER, bg, &bg_pre, 1,
          &(pixman_box32_t){.x1 = x1 * s, .x2 = x2 * s, .y1 = g_rt->bar_top * s,
                            .y2 = (g_rt->bar_top + buf_h) * s});
    }
    uint32_t text_x = x1 + st->pad_l;
    if (st->center) {
      uint32_t body_w = x2 - x1;
      uint32_t inner = body_w - st->pad_l - st->pad_r;
      if (tw < inner)
        text_x = x1 + st->pad_l + (inner - tw) / 2;
    }
    draw_text(text, text_x, y, fg, fg_mask, NULL, &st->fg, NULL, max_x, buf_h);
  }
}

static int alt_index(const char *module) {
  for (int i = 0; i < g_cfg.alt_count; i++)
    if (strcmp(g_cfg.alts[i].module, module) == 0)
      return i;
  return -1;
}

// Format string with format-alt applied when toggled.
static const char *module_fmt(const char *module, const char *fallback,
                              const Bar *bar) {
  int ai = alt_index(module);
  return (ai >= 0 && bar->alt_on[ai]) ? g_cfg.alts[ai].fmt : fallback;
}

// Fill custom module text and CSS/action name; false when disabled
static bool custom_module_text(const Bar *bar, int ci, char *dst, size_t dstsz,
                               char *name, size_t namesz) {
  if (ci < 0 || ci >= g_cfg.custom_count || !g_cfg.customs[ci].enabled)
    return false;
  const MangoCustomModule *cm = &g_cfg.customs[ci];
  snprintf(name, namesz, "custom-%s", cm->name);
  format_value(module_fmt(name, cm->format, bar), cm->output, "", dst, dstsz);
  return true;
}

// Scale and draw a tray icon (nearest neighbor)
static void draw_tray_icon(pixman_image_t *dst, pixman_image_t *icon,
                           int dst_size, int dx, int dy) {
  if (!icon || dst_size <= 0)
    return;
  int scale = g_draw_scale > 0 ? (int)g_draw_scale : 1;
  int ds = dst_size * scale;
  int sw = pixman_image_get_width(icon);
  int sh = pixman_image_get_height(icon);
  if (sw <= 0 || sh <= 0)
    return;
  const uint32_t *src = (const uint32_t *)pixman_image_get_data(icon);
  pixman_image_t *scaled = pixman_image_create_bits(
      PIXMAN_a8r8g8b8, ds, ds, NULL, ds * 4);
  if (!scaled)
    return;
  uint32_t *dstbuf = (uint32_t *)pixman_image_get_data(scaled);
  if (ds >= sw && ds >= sh) {
    // Upscale: bilinear.
    for (int yy = 0; yy < ds; yy++) {
      double sy = ((double)yy + 0.5) * sh / ds - 0.5;
      if (sy < 0)
        sy = 0;
      int y0 = (int)sy;
      int y1 = y0 + 1 < sh ? y0 + 1 : y0;
      double fy = sy - y0;
      const uint32_t *row0 = src + (size_t)y0 * sw;
      const uint32_t *row1 = src + (size_t)y1 * sw;
      for (int xx = 0; xx < ds; xx++) {
        double sx = ((double)xx + 0.5) * sw / ds - 0.5;
        if (sx < 0)
          sx = 0;
        int x0 = (int)sx;
        int x1 = x0 + 1 < sw ? x0 + 1 : x0;
        double fx = sx - x0;
        uint32_t p00 = row0[x0], p01 = row0[x1];
        uint32_t p10 = row1[x0], p11 = row1[x1];
        uint32_t out[4];
        for (int c = 0; c < 4; c++) {
          int sh_ = (3 - c) * 8; // high byte first: A, R, G, B
          double t =
              ((p00 >> sh_) & 0xff) * (1 - fx) * (1 - fy) +
              ((p01 >> sh_) & 0xff) * fx * (1 - fy) +
              ((p10 >> sh_) & 0xff) * (1 - fx) * fy +
              ((p11 >> sh_) & 0xff) * fx * fy;
          out[c] = (uint32_t)(t + 0.5);
          if (out[c] > 255)
            out[c] = 255;
        }
        dstbuf[yy * ds + xx] =
            (out[0] << 24) | (out[1] << 16) | (out[2] << 8) | out[3];
      }
    }
  } else {
    // Downscale: exact area average, avoids aliasing on edges.
    for (int yy = 0; yy < ds; yy++) {
      double y0f = (double)yy * sh / ds;
      double y1f = (double)(yy + 1) * sh / ds;
      int y0 = (int)y0f;
      int y1 = (int)ceil(y1f);
      if (y1 > sh)
        y1 = sh;
      if (y1 <= y0)
        y1 = y0 + 1;
      for (int xx = 0; xx < ds; xx++) {
        double x0f = (double)xx * sw / ds;
        double x1f = (double)(xx + 1) * sw / ds;
        int x0 = (int)x0f;
        int x1 = (int)ceil(x1f);
        if (x1 > sw)
          x1 = sw;
        if (x1 <= x0)
          x1 = x0 + 1;
        double area = (x1f - x0f) * (y1f - y0f);
        double acc[4] = {0, 0, 0, 0};
        for (int sy = y0; sy < y1; sy++) {
          double wy = fmin((double)(sy + 1), y1f) - fmax((double)sy, y0f);
          if (wy <= 0)
            continue;
          const uint32_t *row = src + (size_t)sy * sw;
          for (int sx = x0; sx < x1; sx++) {
            double wx = fmin((double)(sx + 1), x1f) - fmax((double)sx, x0f);
            if (wx <= 0)
              continue;
            double w = wx * wy / area;
            uint32_t p = row[sx];
            acc[0] += ((p >> 24) & 0xff) * w;
            acc[1] += ((p >> 16) & 0xff) * w;
            acc[2] += ((p >> 8) & 0xff) * w;
            acc[3] += (p & 0xff) * w;
          }
        }
        uint32_t out[4];
        for (int c = 0; c < 4; c++) {
          out[c] = (uint32_t)(acc[c] + 0.5);
          if (out[c] > 255)
            out[c] = 255;
        }
        dstbuf[yy * ds + xx] =
            (out[0] << 24) | (out[1] << 16) | (out[2] << 8) | out[3];
      }
    }
  }
  pixman_image_composite32(PIXMAN_OP_OVER, scaled, NULL, dst, 0, 0, 0, 0,
                           dx * scale, dy * scale, ds, ds);
  pixman_image_unref(scaled);
}

typedef struct {
  const char *text;
  ModuleStyle *st;
  const char *module;
  int tag;
  bool is_tray;
  uint32_t width;
  int tray_icon_size;
} ModuleEntry;

typedef struct {
  ModuleEntry e;
  EntryGeom g;
} LaidEntry;

// Per-module max display width in pixels; 0 = unlimited.
static int module_max_length(const char *module) {
  for (int i = 0; i < g_cfg.max_len_count; i++)
    if (strcmp(g_cfg.max_lens[i].module, module) == 0)
      return g_cfg.max_lens[i].max_length;
  return 0;
}

// Truncate text so its rendered width (with "...") is at most max_px.
static void truncate_text_to_width(char *dest, const char *src,
                                   size_t dest_size, uint32_t max_px) {
  char tmp[256];
  int maxc = 256;
  while (maxc > 0) {
    truncate_utf8_string(tmp, src, sizeof(tmp), maxc);
    int32_t mn, mx;
    uint32_t tw = text_metrics(tmp, &mn, &mx);
    if (tw <= max_px || maxc <= 1) {
      snprintf(dest, dest_size, "%s", tmp);
      return;
    }
    // Step down by 8, but never skip the one-character fallback.
    maxc = maxc > 8 ? maxc - 8 : 1;
  }
  dest[0] = '\0';
}

// Fill entries for one module id; returns the number of entries added.
static int append_module_entries(Bar *bar, int id, ModuleEntry *ents, int max,
                                 char (*texts)[256], char (*names)[96],
                                 int *text_n, int *name_n) {
  int n = 0;
  char *dst;
  time_t now = time(NULL);
  struct tm *tm = localtime(&now);

  // Custom modules use ids M_CUSTOM + index, so they can't be matched by a
  // single switch case; handle them before the fixed-module switch.
  if (id >= M_CUSTOM && id < M_CUSTOM + MANGOBAR_MAX_CUSTOM) {
    int ci = id - M_CUSTOM;
    if (!custom_module_text(bar, ci, texts[(*text_n)], 256,
                            names[(*name_n)], 96))
      return 0;
    if (texts[(*text_n)][0] == '\0')
      return 0;
    ModuleEntry *me = &ents[n++];
    *me = (ModuleEntry){.text = texts[(*text_n)++],
                        .st = &g_rt->st_custom[ci],
                        .module = names[(*name_n)++],
                        .tag = -1};
    int ml = module_max_length(me->module);
    if (ml > 0)
      truncate_text_to_width((char *)me->text, me->text, 256, (uint32_t)ml);
    return n;
  }

  // Battery instances use ids M_BATTERY + index into g_cfg.batteries, so
  // "battery" and "battery#BAT0"/"battery#BAT1" can be shown separately.
  if (id >= M_BATTERY && id < M_BATTERY + MANGOBAR_MAX_BATTERIES) {
    int bi = id - M_BATTERY;
    if (bi >= g_cfg.battery_count)
      return 0;
    MangoBatteryCfg *bc = &g_cfg.batteries[bi];
    if (!bc->enabled || !bar->battery_present[bi])
      return 0;
    if (bc->hide_on_ac && bar->battery_on_ac[bi])
      return 0;
    const char *icon;
    if (strncmp(bar->battery_status[bi], "Charging", 8) == 0)
      icon = bc->icon_charging;
    else if (strncmp(bar->battery_status[bi], "Full", 4) == 0)
      icon = bc->icon_full;
    else
      icon = level_icon(bc->icons, bc->icon_count, bar->battery_pct[bi]);
    dst = texts[(*text_n)++];
    format_battery(module_fmt(bc->name, bc->fmt, bar), bar->battery_pct[bi],
                   bar->battery_status[bi], icon,
                   bar->battery_on_ac[bi] ? bc->icon_ac : "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_battery,
                              .module = bc->name, .tag = -1};
    return n;
  }

  switch (id) {
  case M_TAGS:
    if (bar->overview_mode) {
      if (max > 0)
        ents[n++] = (ModuleEntry){.text = g_cfg.overview_label,
                                  .st = &g_rt->st_overview, .module = "tags",
                                  .tag = -1};
    } else {
      for (int i = 0; i < bar->tag_count && n < max; i++) {
        if (g_cfg.only_occupied && !(bar->ctags & (1 << i)) &&
            !(bar->atags & (1 << i)) && !(g_cfg.pinned_tags & (1 << i)))
          continue;
        ModuleStyle *st;
        if (bar->urg & (1 << i))
          st = &g_rt->st_tags[2];
        else if (bar->mtags & (1 << i))
          st = &g_rt->st_tags[0];
        else if (bar->ctags & (1 << i))
          st = &g_rt->st_tags[1];
        else
          st = &g_rt->st_tags[3];
        if (bar->hover_tag == i) {
          g_rt->st_tags_hover_scratch = *st;
          apply_css_resolved(&g_rt->st_tags_hover_scratch, g_rt->st_tag_hover_css);
          st = &g_rt->st_tags_hover_scratch;
        }
        ents[n++] = (ModuleEntry){.text = g_cfg.tag_names[i], .st = st,
                                  .module = "tags", .tag = i};
      }
    }
    break;
  case M_LAYOUT:
    dst = texts[(*text_n)++];
    format_value(g_cfg.layout_format, bar->layout, "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_layout,
                              .module = "layout", .tag = -1};
    break;
  case M_TITLE:
    if (bar->title[0]) {
      dst = texts[(*text_n)++];
      format_value(g_cfg.title_format, bar->title, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_title,
                                .module = "title", .tag = -1};
    }
    break;
  case M_CPU:
    {
      char usagestr[16];
      char loadstr[32];
      snprintf(usagestr, sizeof(usagestr), "%d", bar->cpu_pct);
      snprintf(loadstr, sizeof(loadstr), "%.2f", bar->cpu_load);
      dst = texts[(*text_n)++];
      format_value_full(module_fmt("cpu", g_cfg.cpu_format, bar), usagestr,
                        loadstr, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_cpu,
                                .module = "cpu", .tag = -1};
    }
    break;
  case M_MEM:
    dst = texts[(*text_n)++];
    format_memory(module_fmt("mem", g_cfg.mem_format, bar), bar->mem_pct,
                  bar->mem_used_bytes, bar->mem_total_bytes,
                  bar->mem_avail_bytes, g_cfg.memory_unit, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_mem, .module = "mem",
                              .tag = -1};
    break;
  case M_TEMPERATURE:
    {
      if (!g_rt->temperature_present) {
        dst = texts[(*text_n)++];
        snprintf(dst, 256, "%s", "unknown");
        ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_temperature,
                                  .module = "temperature", .tag = -1};
        break;
      }
      const MangoTemperatureCfg *tc = &g_cfg.temperature;
      bool critical = tc->critical_threshold >= 0 &&
                      g_rt->temperature_c >= tc->critical_threshold;
      bool warning = tc->warning_threshold >= 0 &&
                     g_rt->temperature_c >= tc->warning_threshold;
      const char *fmt = module_fmt("temperature", tc->fmt, bar);
      ModuleStyle *st = &g_rt->st_temperature;
      if (critical) {
        if (tc->fmt_critical[0])
          fmt = tc->fmt_critical;
        st = &g_rt->st_temperature_critical;
      } else if (warning) {
        if (tc->fmt_warning[0])
          fmt = tc->fmt_warning;
        st = &g_rt->st_temperature_warning;
      }
      int fahrenheit = temperature_fahrenheit(g_rt->temperature_milli);
      int kelvin = temperature_kelvin(g_rt->temperature_milli);
      const char *ticon =
          temperature_icon(tc->icons, tc->icon_count, g_rt->temperature_c,
                           tc->critical_threshold);
      dst = texts[(*text_n)++];
      format_temperature(fmt, g_rt->temperature_c, fahrenheit, kelvin, ticon,
                         dst, 256);
      if (!dst[0])
        break;
      ents[n++] = (ModuleEntry){.text = dst, .st = st,
                                .module = "temperature", .tag = -1};
    }
    break;
  case M_BRIGHTNESS:
    {
      const char *bicon = level_icon(g_cfg.brightness_icons,
                                     g_cfg.brightness_icon_count,
                                     bar->brightness_pct);
      dst = texts[(*text_n)++];
      format_int(module_fmt("brightness", g_cfg.brightness_fmt, bar),
                 bar->brightness_pct, bicon, dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_brightness,
                                .module = "brightness", .tag = -1};
    }
    break;
  case M_VOLUME:
    {
      int ai = alt_index("volume");
      const char *fmt;
      const char *icon;
      if (ai >= 0 && bar->alt_on[ai]) {
        fmt = g_cfg.alts[ai].fmt;
        icon = level_icon(g_cfg.volume_icons, g_cfg.volume_icon_count,
                          bar->volume_pct);
      } else if (bar->volume_muted) {
        fmt = g_cfg.volume_fmt_muted;
        icon = g_cfg.volume_muted_icon;
      } else {
        fmt = g_cfg.volume_fmt;
        icon = level_icon(g_cfg.volume_icons, g_cfg.volume_icon_count,
                          bar->volume_pct);
      }
      dst = texts[(*text_n)++];
      format_volume(fmt, bar->volume_pct, icon,
                    bar->volume_bt ? g_cfg.volume_bt_icon : "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_volume,
                                .module = "volume", .tag = -1};
    }
    break;
  case M_CLOCK_TIME:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock", g_cfg.clock_time_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock, .module = "clock",
                              .tag = -1};
    break;
  case M_CLOCK_DATE:
    dst = texts[(*text_n)++];
    strftime(dst, 256, module_fmt("clock.date", g_cfg.clock_date_format, bar),
             tm);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_clock_date,
                              .module = "clock.date", .tag = -1};
    break;
  case M_KEYMODE:
    dst = texts[(*text_n)++];
    format_value(module_fmt("keymode", g_cfg.keymode_format, bar), bar->keymode,
                 "", dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keymode,
                              .module = "keymode", .tag = -1};
    break;
  case M_KBLAYOUT:
    dst = texts[(*text_n)++];
    format_keyboardlayout(
        module_fmt("keyboardlayout", g_cfg.keyboardlayout_format, bar),
        &bar->kb_layout, dst, 256);
    ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_keyboardlayout,
                              .module = "keyboardlayout", .tag = -1};
    break;
  case M_NETWORK:
    {
      int ai = alt_index("network");
      dst = texts[(*text_n)++];
      const char *icon =
          network_icon(g_cfg.network_icon_wifi, g_cfg.network_icon_ethernet,
                       g_cfg.network_icon_disconnected, bar->net_up,
                       bar->net_kind);
      const char *status = bar->net_up ? "connected" : "disconnected";
      const char *type = !bar->net_up ? ""
                         : bar->net_kind == 2 ? "wifi"
                         : bar->net_kind == 1 ? "ethernet"
                                              : "";
      const char *signal = "";
      char strength[16] = "";
      if (bar->net_signal_valid) {
        int pct = signal_percent(bar->net_dbm);
        signal = level_icon(g_cfg.network_signal_icons,
                            g_cfg.network_signal_icon_count, pct);
        snprintf(strength, sizeof(strength), "%d", pct);
      }
      if (ai >= 0 && bar->alt_on[ai]) {
        char down[32], up[32];
        format_speed(bar->net_rx_kbps, down, sizeof(down));
        format_speed(bar->net_tx_kbps, up, sizeof(up));
        format_network(g_cfg.alts[ai].fmt, bar->net_ifname, bar->net_ipaddr,
                       bar->net_ssid, signal, strength, down, up, status, type,
                       icon, dst, 256);
      } else {
        const char *fmt = g_cfg.network_format;
        if (!bar->net_up) {
          if (g_cfg.network_format_disconnected[0])
            fmt = g_cfg.network_format_disconnected;
        } else if (bar->net_kind == 2) {
          if (g_cfg.network_format_wifi[0])
            fmt = g_cfg.network_format_wifi;
        } else if (bar->net_kind == 1) {
          if (g_cfg.network_format_ethernet[0])
            fmt = g_cfg.network_format_ethernet;
        }
        format_network(fmt, bar->net_ifname, bar->net_ipaddr, bar->net_ssid,
                       signal, strength, "", "", status, type, icon, dst, 256);
      }
      ModuleStyle *nst = &g_rt->st_network;
      if (!bar->net_up)
        nst = &g_rt->st_network_disconnected;
      else if (bar->net_kind == 2)
        nst = &g_rt->st_network_wifi;
      else if (bar->net_kind == 1)
        nst = &g_rt->st_network_ethernet;
      else
        nst = &g_rt->st_network_connected;
      ents[n++] = (ModuleEntry){.text = dst, .st = nst, .module = "network",
                                .tag = -1};
    }
    break;
  case M_HIDE_CLIENTS:
    if (bar->hideclients > 0) {
      dst = texts[(*text_n)++];
      format_int(module_fmt("hideclients", g_cfg.hide_clients_format, bar),
                 bar->hideclients, "", dst, 256);
      ents[n++] = (ModuleEntry){.text = dst, .st = &g_rt->st_hide_clients,
                                .module = "hideclients", .tag = -1};
    }
    break;
  case M_TRAY:
    {
      int tvis = 0;
      if (tray && tray_visible_items(tray, &tvis) && tvis > 0) {
        int tsize = g_cfg.tray_icon_size > 0
                        ? g_cfg.tray_icon_size
                        : (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        if (tsize < 8)
          tsize = 8;
        if (tsize > (int)g_rt->bar_h - 2 * g_cfg.tray_pad)
          tsize = (int)g_rt->bar_h - 2 * g_cfg.tray_pad;
        uint32_t tw = (uint32_t)(tvis * tsize + (tvis - 1) * g_cfg.tray_gap +
                                 g_rt->st_tray.pad_l + g_rt->st_tray.pad_r +
                                 g_rt->st_tray.margin_l + g_rt->st_tray.margin_r);
        ents[n++] = (ModuleEntry){.module = "tray",
                                  .st = &g_rt->st_tray,
                                  .tag = -1,
                                  .is_tray = true,
                                  .width = tw,
                                  .tray_icon_size = tsize};
      }
    }
    break;
  default:
    break;
  }
  // Apply per-module max width to the formatted text (tags keep their short
  // labels untouched).
  for (int i = 0; i < n; i++) {
    if (strcmp(ents[i].module, "tags") == 0)
      continue;
    int ml = module_max_length(ents[i].module);
    if (ml > 0)
      truncate_text_to_width((char *)ents[i].text, ents[i].text, 256,
                             (uint32_t)ml);
  }
  return n;
}

static int build_module_entries(Bar *bar, const int *order, int count,
                                ModuleEntry *ents, int max,
                                char (*texts)[256], char (*names)[96],
                                int *text_n, int *name_n) {
  int n = 0;
  for (int i = 0; i < count && n < max; i++)
    n += append_module_entries(bar, order[i], ents + n, max - n, texts, names,
                               text_n, name_n);
  return n;
}

// Truncate text to available width (with "..."), for the window module.
// `extra` is the module's horizontal padding + margins: the text plus that
// amount must fit inside `avail` so the whole module box stays within bounds.
static void fit_text_width(const char *text, char *out, size_t outsz,
                           uint32_t avail, uint32_t extra) {
  char tmp[256];
  int maxc = 256;
  while (maxc > 0) {
    truncate_utf8_string(tmp, text, sizeof(tmp), maxc);
    int32_t mn, mx;
    uint32_t tw = text_metrics(tmp, &mn, &mx);
    if (tw + extra <= avail || maxc <= 1) {
      snprintf(out, outsz, "%s", tmp);
      return;
    }
    // Step down by 8, but never skip the one-character fallback: otherwise
    // the loop would exit at maxc == 0 and return an empty string, making
    // the window module disappear entirely when space is tight.
    maxc = maxc > 8 ? maxc - 8 : 1;
  }
  out[0] = '\0';
}

static uint32_t module_entry_width(const ModuleEntry *e) {
  if (e->is_tray)
    return e->width;
  if (!e->text || !*e->text)
    return 0;
  int32_t mn, mx;
  uint32_t tw = text_metrics(e->text, &mn, &mx);
  uint32_t body = tw + e->st->pad_l + e->st->pad_r;
  uint32_t mw = body + e->st->margin_l + e->st->margin_r;
  if ((int)mw < e->st->min_width)
    mw = (uint32_t)e->st->min_width;
  return mw;
}

static EntryGeom layout_tray_entry(Bar *bar, const ModuleEntry *e, uint32_t x,
                                   uint32_t max_x, uint32_t buf_h) {
  EntryGeom g = {.x0 = x, .x1 = x, .x2 = x, .end = x + e->width, .paint = x};
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  uint32_t tray_x1 = x + g_rt->st_tray.margin_l;
  uint32_t tray_body_w =
      e->width - g_rt->st_tray.margin_l - g_rt->st_tray.margin_r;
  if (tray_x1 + tray_body_w > max_x)
    tray_body_w = max_x > tray_x1 ? max_x - tray_x1 : 0;
  g.x1 = tray_x1;
  g.x2 = tray_x1 + tray_body_w;
  g.paint = g.x2;
  int tpad = g_rt->st_tray.pad_l > 0 ? g_rt->st_tray.pad_l : g_cfg.tray_pad;
  int tsize = e->tray_icon_size;
  uint32_t cur = tray_x1;
  for (int i = 0; i < count; i++) {
    uint32_t x2 = cur + (uint32_t)tsize + (uint32_t)tpad +
                  (uint32_t)g_rt->st_tray.pad_r;
    record_tray_hotspot(bar, items[i], cur, x2);
    if (x2 > g.paint)
      g.paint = x2;
    cur += (uint32_t)(tsize + g_cfg.tray_gap);
  }
  (void)buf_h;
  return g;
}

static void paint_tray_entry(Bar *bar, const ModuleEntry *e, const EntryGeom *g,
                             uint32_t y, pixman_image_t *fg,
                             pixman_image_t *fg_mask, pixman_image_t *bg,
                             uint32_t buf_h) {
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  uint32_t tray_x1 = g->x1;
  uint32_t tray_body_w = g->x2 > g->x1 ? g->x2 - g->x1 : 0;
  if (bar_bg_cr && tray_body_w > 0) {
    cairo_pattern_t *pat = NULL;
    if (g_rt->st_tray.bg_gradient) {
      double x1d = (double)tray_x1, y1d = (double)g_rt->bar_top;
      double x2d = (double)(tray_x1 + tray_body_w), y2d = (double)g_rt->bar_top;
      if (g_rt->st_tray.gradient_dir == 1) { // to top: vertical, bottom -> top
        x2d = x1d;
        y1d = (double)(g_rt->bar_top + buf_h);
        y2d = (double)g_rt->bar_top;
      } else if (g_rt->st_tray.gradient_dir == 2) { // to left: right -> left
        y2d = y1d;
        x1d = (double)(tray_x1 + tray_body_w);
        x2d = (double)tray_x1;
      } else if (g_rt->st_tray.gradient_dir == 3) { // to right: left -> right
        y2d = y1d;
      } else { // to bottom: vertical, top -> bottom
        x2d = x1d;
        y2d = (double)(g_rt->bar_top + buf_h);
      }
      double r0, g0, b0, a0, r1, g1, b1, a1;
      pixman_color_to_doubles(&g_rt->st_tray.bg, &r0, &g0, &b0, &a0);
      pixman_color_to_doubles(&g_rt->st_tray.gradient_end, &r1, &g1, &b1, &a1);
      pat = cairo_pattern_create_linear(x1d, y1d, x2d, y2d);
      cairo_pattern_add_color_stop_rgba(pat, 0.0, r0, g0, b0, a0);
      cairo_pattern_add_color_stop_rgba(pat, 1.0, r1, g1, b1, a1);
      cairo_set_source(bar_bg_cr, pat);
    } else {
      double tr, tg, tb, ta;
      pixman_color_to_doubles(&g_rt->st_tray.bg, &tr, &tg, &tb, &ta);
      cairo_set_source_rgba(bar_bg_cr, tr, tg, tb, ta);
    }
    cairo_rounded_rect(bar_bg_cr, tray_x1, g_rt->bar_top, (double)tray_body_w,
                       (double)buf_h, module_radius(&g_rt->st_tray, buf_h));
    cairo_fill(bar_bg_cr);
    if (pat)
      cairo_pattern_destroy(pat);
  }
  uint32_t cur = tray_x1;
  int tpad = g_rt->st_tray.pad_l > 0 ? g_rt->st_tray.pad_l : g_cfg.tray_pad;
  int tsize = e->tray_icon_size;
  for (int i = 0; i < count; i++) {
    int dx = (int)cur + tpad;
    int dy = g_rt->bar_top + ((int)buf_h - tsize) / 2;
    draw_tray_icon(bg, tray_item_icon(items[i]), tsize, dx, dy);
    cur += (uint32_t)(tsize + g_cfg.tray_gap);
  }
}

static uint64_t hash_mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 1099511628211ULL;
  return h;
}

static uint64_t style_sig(const ModuleStyle *st) {
  uint64_t h = 1469598103934665603ULL;
  h = hash_mix(h, ((uint64_t)st->fg.red << 48) | ((uint64_t)st->fg.green << 32) |
                      ((uint64_t)st->fg.blue << 16) | st->fg.alpha);
  h = hash_mix(h, ((uint64_t)st->bg.red << 48) | ((uint64_t)st->bg.green << 32) |
                      ((uint64_t)st->bg.blue << 16) | st->bg.alpha);
  h = hash_mix(h, ((uint64_t)st->gradient_end.red << 48) |
                      ((uint64_t)st->gradient_end.green << 32) |
                      ((uint64_t)st->gradient_end.blue << 16) |
                      st->gradient_end.alpha);
  h = hash_mix(h, (uint64_t)(st->bg_gradient ? 1u : 0u) |
                      ((uint64_t)(st->gradient_dir & 3) << 1) |
                      ((uint64_t)(st->center ? 1u : 0u) << 3));
  h = hash_mix(h, ((uint64_t)(uint32_t)st->pad_l << 48) |
                      ((uint64_t)(uint32_t)st->pad_r << 32) |
                      ((uint64_t)(uint32_t)st->margin_l << 16) |
                      (uint64_t)(uint32_t)st->margin_r);
  h = hash_mix(h, ((uint64_t)(uint32_t)st->radius << 32) |
                      (uint64_t)(uint32_t)st->min_width);
  return h;
}

static void clear_box(pixman_image_t *img, int x0, int y0, int x1, int y1) {
  if (!img || x1 <= x0 || y1 <= y0)
    return;
  pixman_color_t transparent = {0, 0, 0, 0};
  pixman_image_fill_boxes(PIXMAN_OP_SRC, img, &transparent, 1,
                          &(pixman_box32_t){x0, y0, x1, y1});
}

static void blit_clipped(pixman_image_t *src, pixman_image_t *dst, int dx,
                         int dy, int cx0, int cy0, int cx1, int cy1) {
  if (!src || !dst)
    return;
  int w = pixman_image_get_width(src);
  int h = pixman_image_get_height(src);
  int x0 = dx > cx0 ? dx : cx0;
  int y0 = dy > cy0 ? dy : cy0;
  int x1 = dx + w < cx1 ? dx + w : cx1;
  int y1 = dy + h < cy1 ? dy + h : cy1;
  if (x1 <= x0 || y1 <= y0)
    return;
  pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, dst, x0 - dx, y0 - dy, 0,
                           0, x0, y0, x1 - x0, y1 - y0);
}

static void entry_signature(const Bar *bar, const ModuleEntry *e, char *ident,
                            size_t idsz, char *key, size_t ksz) {
  if (e->tag >= 0)
    snprintf(ident, idsz, "%s#%d", e->module ? e->module : "", e->tag);
  else
    snprintf(ident, idsz, "%s", e->module ? e->module : "");
  int o = snprintf(key, ksz, "%s|%d|%016llx|%u", ident, bar->scale,
                   (unsigned long long)style_sig(e->st), e->width);
  if (o < 0)
    o = 0;
  if ((size_t)o >= ksz) {
    key[ksz - 1] = '\0';
    return;
  }
  if (e->is_tray) {
    int n = 0;
    MangobarTrayItem **items = tray_visible_items(tray, &n);
    uint64_t th = 1469598103934665603ULL;
    for (int i = 0; i < n; i++) {
      const char *id = tray_item_id(items[i]);
      for (const char *p = id ? id : ""; *p; p++)
        th = hash_mix(th, (unsigned char)*p);
      th = hash_mix(th, tray_item_icon_rev(items[i]));
      th = hash_mix(th, (uint64_t)(uintptr_t)items[i]);
    }
    if ((size_t)o < ksz - 16)
      snprintf(key + o, ksz - (size_t)o, "|t%016llx|s%d|n%d",
               (unsigned long long)th, e->tray_icon_size, n);
  } else if ((size_t)o < ksz - 1) {
    snprintf(key + o, ksz - (size_t)o, "|%s", e->text ? e->text : "");
  }
}

static pixman_image_t *render_entry_raster(Bar *bar, const LaidEntry *le,
                                           uint32_t y, uint32_t buf_h,
                                           int scale, int top) {
  int x0 = (int)(le->g.x0 * (uint32_t)scale);
  int x1 = (int)(le->g.paint * (uint32_t)scale);
  int y0 = top * scale;
  int h = (int)buf_h * scale;
  if (x1 <= x0 || h <= 0)
    return NULL;
  int w = x1 - x0;
  pixman_box32_t box = {x0, y0, x1, y0 + h};
  clear_box(bar->w_bg, box.x1, box.y1, box.x2, box.y2);
  clear_box(bar->w_fg, box.x1, box.y1, box.x2, box.y2);
  clear_box(bar->w_mask, box.x1, box.y1, box.x2, box.y2);

  bar_bg_cr = NULL;
  uint32_t *bgdata = (uint32_t *)pixman_image_get_data(bar->w_bg);
  if (bgdata) {
    cairo_surface_t *cs = cairo_image_surface_create_for_data(
        (unsigned char *)bgdata, CAIRO_FORMAT_ARGB32, bar->width, bar->height,
        bar->width * 4);
    if (cairo_surface_status(cs) == CAIRO_STATUS_SUCCESS) {
      bar_bg_cr = cairo_create(cs);
      cairo_scale(bar_bg_cr, bar->scale, bar->scale);
      cairo_set_antialias(bar_bg_cr, CAIRO_ANTIALIAS_BEST);
    }
    cairo_surface_destroy(cs);
  }

  if (le->e.is_tray)
    paint_tray_entry(bar, &le->e, &le->g, y, bar->w_fg, bar->w_mask, bar->w_bg,
                     buf_h);
  else
    paint_module(bar, le->e.module, le->e.tag, le->e.text, le->e.st, &le->g, y,
                 bar->w_fg, bar->w_mask, bar->w_bg, buf_h);

  if (bar_bg_cr) {
    cairo_destroy(bar_bg_cr);
    bar_bg_cr = NULL;
  }

  pixman_image_t *raster =
      pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, w * 4);
  if (!raster)
    return NULL;
  clear_box(raster, 0, 0, w, h);
  pixman_image_composite32(PIXMAN_OP_OVER, bar->w_bg, NULL, raster, x0, y0, 0,
                           0, 0, 0, w, h);
  pixman_image_set_alpha_map(bar->w_fg, bar->w_mask, 0, 0);
  pixman_image_composite32(PIXMAN_OP_OVER, bar->w_fg, bar->w_mask, raster, x0,
                           y0, x0, y0, 0, 0, w, h);
  return raster;
}

static void bar_clear_slots(Bar *bar) {
  for (int i = 0; i < bar->slot_n; i++) {
    if (bar->slots[i].raster)
      pixman_image_unref(bar->slots[i].raster);
    bar->slots[i].raster = NULL;
  }
  bar->slot_n = 0;
}

static void bar_free_layers(Bar *bar) {
  if (bar->cache)
    pixman_image_unref(bar->cache);
  if (bar->w_fg)
    pixman_image_unref(bar->w_fg);
  if (bar->w_mask)
    pixman_image_unref(bar->w_mask);
  if (bar->w_bg)
    pixman_image_unref(bar->w_bg);
  bar->cache = NULL;
  bar->w_fg = bar->w_mask = bar->w_bg = NULL;
  bar->cache_w = bar->cache_h = 0;
}

static void bar_free_buffers(Bar *bar) {
  for (int i = 0; i < MANGOBAR_BUF_POOL; i++) {
    if (bar->buf[i]) {
      wl_buffer_destroy(bar->buf[i]);
      bar->buf[i] = NULL;
    }
    if (bar->buf_data[i]) {
      munmap(bar->buf_data[i], bar->buf_size[i]);
      bar->buf_data[i] = NULL;
    }
    bar->buf_size[i] = 0;
    bar->buf_busy[i] = false;
  }
  bar->buf_next = 0;
}

static void bar_buffer_release(void *data, struct wl_buffer *wl_buffer) {
  (void)wl_buffer;
  BarBufTag *tag = data;
  if (tag && tag->bar && tag->idx >= 0 && tag->idx < MANGOBAR_BUF_POOL)
    tag->bar->buf_busy[tag->idx] = false;
}

static const struct wl_buffer_listener bar_buffer_listener = {
    .release = bar_buffer_release,
};

static bool bar_ensure_layers(Bar *bar) {
  if (bar->cache && bar->cache_w == bar->width && bar->cache_h == bar->height)
    return true;
  bar_clear_slots(bar);
  bar_free_layers(bar);
  bar_free_buffers(bar);
  bar->dirty.n = 0;
  if (bar->width == 0 || bar->height == 0 || bar->bufsize == 0)
    return false;

  bar->cache = pixman_image_create_bits(PIXMAN_a8r8g8b8, bar->width,
                                        bar->height, NULL, bar->width * 4);
  bar->w_fg = pixman_image_create_bits(PIXMAN_a8r8g8b8, bar->width,
                                       bar->height, NULL, bar->width * 4);
  bar->w_mask = pixman_image_create_bits(PIXMAN_a8, bar->width, bar->height,
                                         NULL, bar->width * 4);
  bar->w_bg = pixman_image_create_bits(PIXMAN_a8r8g8b8, bar->width,
                                       bar->height, NULL, bar->width * 4);
  if (!bar->cache || !bar->w_fg || !bar->w_mask || !bar->w_bg) {
    bar_free_layers(bar);
    return false;
  }
  clear_box(bar->cache, 0, 0, (int)bar->width, (int)bar->height);
  clear_box(bar->w_fg, 0, 0, (int)bar->width, (int)bar->height);
  clear_box(bar->w_mask, 0, 0, (int)bar->width, (int)bar->height);
  clear_box(bar->w_bg, 0, 0, (int)bar->width, (int)bar->height);
  bar->cache_w = bar->width;
  bar->cache_h = bar->height;

  for (int i = 0; i < MANGOBAR_BUF_POOL; i++) {
    int fd = allocate_shm_file(bar->bufsize);
    if (fd < 0) {
      bar_free_buffers(bar);
      bar_free_layers(bar);
      return false;
    }
    void *data =
        mmap(NULL, bar->bufsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
      close(fd);
      bar_free_buffers(bar);
      bar_free_layers(bar);
      return false;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bar->bufsize);
    bar->buf[i] = wl_shm_pool_create_buffer(pool, 0, bar->width, bar->height,
                                            bar->stride,
                                            WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    if (!bar->buf[i]) {
      munmap(data, bar->bufsize);
      bar_free_buffers(bar);
      bar_free_layers(bar);
      return false;
    }
    bar->buf_data[i] = data;
    bar->buf_size[i] = bar->bufsize;
    bar->buf_busy[i] = false;
    bar->buf_tag[i].bar = bar;
    bar->buf_tag[i].idx = i;
    wl_buffer_add_listener(bar->buf[i], &bar_buffer_listener,
                           &bar->buf_tag[i]);
  }
  bar->buf_next = 0;
  bar->paint_all = true;
  bar->mid_painted = false;
  bar->mid_key = 0;
  return true;
}

static bool bar_commit(Bar *bar, const DirtyList *dmg) {
  if (dmg->n == 0)
    return true;
  int idx = -1;
  for (int k = 0; k < MANGOBAR_BUF_POOL; k++) {
    int i = (bar->buf_next + k) % MANGOBAR_BUF_POOL;
    if (bar->buf[i] && !bar->buf_busy[i]) {
      idx = i;
      break;
    }
  }
  if (idx < 0)
    return false;
  memcpy(bar->buf_data[idx], pixman_image_get_data(bar->cache), bar->bufsize);
  wl_surface_set_buffer_scale(bar->wl_surface, bar->scale);
  wl_surface_attach(bar->wl_surface, bar->buf[idx], 0, 0);
  for (int i = 0; i < dmg->n; i++) {
    wl_surface_damage_buffer(bar->wl_surface, dmg->x0[i], dmg->y0[i],
                             dmg->x1[i] - dmg->x0[i], dmg->y1[i] - dmg->y0[i]);
    IPC_LOG("[draw] %s damage %d,%d %dx%d\n", bar->name, dmg->x0[i],
            dmg->y0[i], dmg->x1[i] - dmg->x0[i], dmg->y1[i] - dmg->y0[i]);
  }
  wl_surface_commit(bar->wl_surface);
  bar->buf_busy[idx] = true;
  bar->buf_next = (idx + 1) % MANGOBAR_BUF_POOL;
  return true;
}

static void draw_bar(Bar *bar) {
  IPC_LOG("[draw] %s enter\n", bar->name);
  if (!bar->profile || !bar->rt)
    return; // pending output without a matched profile
  g_rt = bar->rt;
  g_cfg_ptr = &bar->profile->config;
  g_draw_scale = bar->scale > 0 ? (uint32_t)bar->scale : 1;
  g_draw_font = font_for_scale(bar->scale);
  int scale = (int)g_draw_scale;

  if (!bar_ensure_layers(bar))
    return;

  bar->hotspot_count = 0;
  bar->tray_hotspot_count = 0;

  uint32_t y = (uint32_t)g_rt->bar_top + (g_rt->bar_h + font->ascent - font->descent) / 2;
  uint32_t buf_h = g_rt->bar_h;
  int top = g_rt->bar_top;

  LaidEntry laid[BAR_MAX_SLOTS];
  char fit_left[MAX_MODULE_ENTRIES][256];
  char fit_center[MAX_MODULE_ENTRIES][256];
  int laid_n = 0;

  // --- Build right modules (width known before left/center layout) ---
  ModuleEntry right_ents[MAX_MODULE_ENTRIES];
  char right_texts[MAX_MODULE_ENTRIES][256];
  char right_names[MAX_MODULE_ENTRIES][96];
  int rtext_n = 0, rname_n = 0;
  int right_n = build_module_entries(bar, g_cfg.right_order, g_cfg.right_count,
                                     right_ents, MAX_MODULE_ENTRIES,
                                     right_texts, right_names, &rtext_n,
                                     &rname_n);

  // Total right width (no separators between modules)
  uint32_t right_total_w = 0;
  for (int i = 0; i < right_n; i++) {
    right_total_w += module_entry_width(&right_ents[i]);
  }

  uint32_t logical_w = bar->width / (bar->scale > 0 ? (uint32_t)bar->scale : 1);
  uint32_t right_edge = logical_w > g_rt->bar_right ? logical_w - g_rt->bar_right : 0;
  // Right group right-aligned
  uint32_t right_group_left =
      right_edge > right_total_w ? right_edge - right_total_w : 0;

  // --- Center modules (built first: their width decides how much space the
  // left/right groups get) ---
  ModuleEntry center_ents[MAX_MODULE_ENTRIES];
  char center_texts[MAX_MODULE_ENTRIES][256];
  char center_names[MAX_MODULE_ENTRIES][96];
  int ctext_n = 0, cname_n = 0;
  int center_n =
      build_module_entries(bar, g_cfg.center_order, g_cfg.center_count,
                           center_ents, MAX_MODULE_ENTRIES, center_texts,
                           center_names, &ctext_n, &cname_n);
  uint32_t center_cw = 0;
  uint32_t center_title_w = 0;
  bool center_has_title = false;
  for (int i = 0; i < center_n; i++) {
    uint32_t ew = module_entry_width(&center_ents[i]);
    center_cw += ew;
    if (strcmp(center_ents[i].module, "title") == 0) {
      center_title_w = ew;
      center_has_title = true;
    }
  }
  // When center modules exist they are forced to the true screen center; the
  // left/right groups only get the remaining space on their own side. Without
  // center modules the old squeeze behavior is kept unchanged.
  uint32_t center_left = 0, center_right = 0, center_max = 0;
  uint32_t center_title_avail = 0;
  if (center_n > 0) {
    uint32_t usable = right_edge > g_rt->bar_left ? right_edge - g_rt->bar_left : 0;
    center_left = center_cw < usable ? g_rt->bar_left + (usable - center_cw) / 2
                                     : g_rt->bar_left;
    center_right = center_left + center_cw;
    center_max = center_right < right_edge ? center_right : right_edge;
    if (center_has_title) {
      uint32_t fixed_w = center_cw - center_title_w;
      uint32_t space = center_max > center_left &&
                               center_max - center_left > fixed_w
                           ? center_max - center_left - fixed_w
                           : 0;
      uint32_t title_min = center_title_w < 48 ? center_title_w : 48;
      center_title_avail = space > title_min ? space : title_min;
    }
  }

  // --- Left modules (limited by center group or right group) ---
  ModuleEntry scratch[MAX_MODULE_ENTRIES];
  char scratch_texts[MAX_MODULE_ENTRIES][256];
  char scratch_names[MAX_MODULE_ENTRIES][96];
  int stext_n = 0, sname_n = 0;
  int left_n = build_module_entries(bar, g_cfg.left_order, g_cfg.left_count,
                                    scratch, MAX_MODULE_ENTRIES,
                                    scratch_texts, scratch_names, &stext_n,
                                    &sname_n);
  // Fixed left modules keep their natural width; the window is flexible but
  // gets a small floor so it is squeezed instead of vanishing entirely.
  uint32_t fixed_left_w = 0;
  uint32_t title_w = 0;
  bool has_title = false;
  for (int i = 0; i < left_n; i++) {
    if (strcmp(scratch[i].module, "title") == 0) {
      title_w = module_entry_width(&scratch[i]);
      has_title = true;
    } else {
      fixed_left_w += module_entry_width(&scratch[i]);
    }
  }
  // The window is the only flexible module and absorbs the squeeze, so fixed
  // modules (which may come before or after the window) keep their natural
  // width whenever possible.
  uint32_t left_max = center_n > 0 ? center_left : right_group_left;
  uint32_t title_avail = 0;
  if (has_title) {
    uint32_t space = 0;
    if (left_max > g_rt->bar_left && left_max - g_rt->bar_left > fixed_left_w)
      space = left_max - g_rt->bar_left - fixed_left_w;
    uint32_t title_min = title_w < 48 ? title_w : 48;
    title_avail = space > title_min ? space : title_min;
  }

  uint32_t x = g_rt->bar_left;
  for (int i = 0; i < left_n && x < left_max && laid_n < BAR_MAX_SLOTS; i++) {
    const char *text = scratch[i].text;
    if (strcmp(scratch[i].module, "title") == 0 && title_avail > 0 &&
        left_max > x) {
      uint32_t avail = left_max - x;
      if (avail > title_avail)
        avail = title_avail;
      uint32_t extra = scratch[i].st->pad_l + scratch[i].st->pad_r +
                       scratch[i].st->margin_l + scratch[i].st->margin_r;
      int tml = module_max_length("title");
      if (tml > 0 && avail > (uint32_t)tml + extra)
        avail = (uint32_t)tml + extra;
      fit_text_width(text, fit_left[i], sizeof(fit_left[i]), avail, extra);
      text = fit_left[i];
    }
    ModuleEntry me = scratch[i];
    me.text = text;
    EntryGeom g = me.is_tray
                      ? layout_tray_entry(bar, &me, x, left_max, buf_h)
                      : layout_module(bar, me.module, me.tag, me.text, me.st, x,
                                      buf_h, left_max);
    laid[laid_n].e = me;
    laid[laid_n].g = g;
    laid_n++;
    x = g.end;
  }
  uint32_t left_end = x;

  // Right group start: tray first, then right modules
  uint32_t right_start;
  if (center_n > 0) {
    // Right-aligned within the space to the right of the center group.
    right_start = center_right;
    uint32_t rg_left =
        right_edge > right_total_w ? right_edge - right_total_w : 0;
    if (rg_left > right_start)
      right_start = rg_left;
    if (right_start > right_edge)
      right_start = right_edge;
  } else {
    right_start = right_group_left;
    if (right_start < left_end)
      right_start = left_end;
    if (right_start > right_edge)
      right_start = right_edge;
  }

  // Bar background (full width so modules with transparent backgrounds,
  // margins, or rounded corners sit on the #bar backdrop)
  pixman_color_t *mid_color =
      bar->sel ? &g_rt->st_bar_sel.bg : &g_rt->st_bar.bg;
  bool mid_valid = mid_color->alpha > 0 && right_edge > g_rt->bar_left;
  int mid_x0 = (int)(g_rt->bar_left * (uint32_t)scale);
  int mid_x1 = (int)(right_edge * (uint32_t)scale);
  int mid_y0 = top * scale;
  int mid_y1 = (top + (int)buf_h) * scale;
  uint64_t mid_key = hash_mix(
      hash_mix(hash_mix(((uint64_t)mid_color->red << 48) |
                            ((uint64_t)mid_color->green << 32) |
                            ((uint64_t)mid_color->blue << 16) |
                            mid_color->alpha,
                        ((uint64_t)(uint32_t)mid_x0 << 32) |
                            (uint32_t)mid_x1),
                ((uint64_t)(uint32_t)mid_y0 << 32) | (uint32_t)mid_y1),
      (uint64_t)scale);

  // --- Center modules (drawn at the true screen center) ---
  if (center_n > 0) {
    uint32_t cx = center_left;
    for (int i = 0; i < center_n && cx < center_max && laid_n < BAR_MAX_SLOTS;
         i++) {
      const char *text = center_ents[i].text;
      if (strcmp(center_ents[i].module, "title") == 0 &&
          center_title_avail > 0 && center_max > cx) {
        uint32_t ta = center_max - cx;
        if (ta > center_title_avail)
          ta = center_title_avail;
        uint32_t extra = center_ents[i].st->pad_l + center_ents[i].st->pad_r +
                         center_ents[i].st->margin_l +
                         center_ents[i].st->margin_r;
        int tml = module_max_length("title");
        if (tml > 0 && ta > (uint32_t)tml + extra)
          ta = (uint32_t)tml + extra;
        fit_text_width(text, fit_center[i], sizeof(fit_center[i]), ta, extra);
        text = fit_center[i];
      }
      ModuleEntry me = center_ents[i];
      me.text = text;
      EntryGeom g = me.is_tray
                        ? layout_tray_entry(bar, &me, cx, center_max, buf_h)
                        : layout_module(bar, me.module, me.tag, me.text, me.st,
                                        cx, buf_h, center_max);
      laid[laid_n].e = me;
      laid[laid_n].g = g;
      laid_n++;
      cx = g.end;
    }
  }

  // Draw right group
  uint32_t cur_x = right_start;
  for (int i = 0; i < right_n && laid_n < BAR_MAX_SLOTS; i++) {
    if (cur_x >= right_edge)
      break;
    ModuleEntry me = right_ents[i];
    EntryGeom g = me.is_tray
                      ? layout_tray_entry(bar, &me, cur_x, right_edge, buf_h)
                      : layout_module(bar, me.module, me.tag, me.text, me.st,
                                      cur_x, buf_h, right_edge);
    laid[laid_n].e = me;
    laid[laid_n].g = g;
    laid_n++;
    cur_x = g.end;
  }

  DirtyList dmg = {0};
  if (bar->paint_all)
    dirty_add(&dmg, 0, 0, (int)bar->width, (int)bar->height);

  if (mid_valid != bar->mid_painted || mid_key != bar->mid_key ||
      (mid_valid && (mid_x0 != bar->mid_x0 || mid_x1 != bar->mid_x1))) {
    if (bar->mid_painted)
      dirty_add(&dmg, bar->mid_x0, mid_y0, bar->mid_x1, mid_y1);
    if (mid_valid)
      dirty_add(&dmg, mid_x0, mid_y0, mid_x1, mid_y1);
  }

  BarSlot next[BAR_MAX_SLOTS];
  memset(next, 0, sizeof(next));
  bool prev_used[BAR_MAX_SLOTS];
  memset(prev_used, 0, sizeof(prev_used));
  int next_n = 0;

  for (int i = 0; i < laid_n && next_n < BAR_MAX_SLOTS; i++) {
    LaidEntry *le = &laid[i];
    BarSlot *ns = &next[next_n];
    entry_signature(bar, &le->e, ns->ident, sizeof(ns->ident), ns->key,
                    sizeof(ns->key));
    ns->x0 = le->g.x0 * (uint32_t)scale;
    ns->x1 = le->g.paint * (uint32_t)scale;
    ns->y0 = (uint32_t)(top * scale);
    ns->y1 = (uint32_t)((top + (int)buf_h) * scale);
    bool painted = ns->x1 > ns->x0 && ns->y1 > ns->y0;

    BarSlot *ps = NULL;
    for (int k = 0; k < bar->slot_n; k++) {
      if (!prev_used[k] && strcmp(bar->slots[k].ident, ns->ident) == 0) {
        ps = &bar->slots[k];
        prev_used[k] = true;
        break;
      }
    }
    bool rect_same =
        ps && ps->x0 == ns->x0 && ps->x1 == ns->x1 && ps->y0 == ns->y0 &&
        ps->y1 == ns->y1;
    bool key_same = ps && strcmp(ps->key, ns->key) == 0;

    if (ps && key_same && !bar->paint_all) {
      ns->raster = ps->raster;
      ps->raster = NULL;
      if (!rect_same) {
        if (ps->x1 > ps->x0)
          dirty_add(&dmg, (int)ps->x0, (int)ps->y0, (int)ps->x1, (int)ps->y1);
        if (painted)
          dirty_add(&dmg, (int)ns->x0, (int)ns->y0, (int)ns->x1, (int)ns->y1);
      }
    } else {
      if (painted)
        ns->raster = render_entry_raster(bar, le, y, buf_h, scale, top);
      if (ps) {
        if (ps->x1 > ps->x0)
          dirty_add(&dmg, (int)ps->x0, (int)ps->y0, (int)ps->x1, (int)ps->y1);
        if (ps->raster)
          pixman_image_unref(ps->raster);
        ps->raster = NULL;
      }
      if (painted)
        dirty_add(&dmg, (int)ns->x0, (int)ns->y0, (int)ns->x1, (int)ns->y1);
    }
    next_n++;
  }
  for (int k = 0; k < bar->slot_n; k++) {
    if (prev_used[k])
      continue;
    if (bar->slots[k].x1 > bar->slots[k].x0)
      dirty_add(&dmg, (int)bar->slots[k].x0, (int)bar->slots[k].y0,
                (int)bar->slots[k].x1, (int)bar->slots[k].y1);
    if (bar->slots[k].raster)
      pixman_image_unref(bar->slots[k].raster);
  }
  memcpy(bar->slots, next, sizeof(BarSlot) * (size_t)next_n);
  bar->slot_n = next_n;
  bar->mid_painted = mid_valid;
  bar->mid_x0 = mid_x0;
  bar->mid_x1 = mid_x1;
  bar->mid_key = mid_key;
  bar->paint_all = false;

  pixman_color_t mid_pre = pixman_premultiply(mid_color);
  for (int r = 0; r < dmg.n; r++) {
    clear_box(bar->cache, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
    if (mid_valid) {
      int x0 = mid_x0 > dmg.x0[r] ? mid_x0 : dmg.x0[r];
      int y0 = mid_y0 > dmg.y0[r] ? mid_y0 : dmg.y0[r];
      int x1 = mid_x1 < dmg.x1[r] ? mid_x1 : dmg.x1[r];
      int y1 = mid_y1 < dmg.y1[r] ? mid_y1 : dmg.y1[r];
      if (x1 > x0 && y1 > y0)
        pixman_image_fill_boxes(PIXMAN_OP_SRC, bar->cache, &mid_pre, 1,
                                &(pixman_box32_t){x0, y0, x1, y1});
    }
    for (int i = 0; i < next_n; i++)
      blit_clipped(next[i].raster, bar->cache, (int)next[i].x0,
                   (int)next[i].y0, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
  }

  if (getenv("MANGOBAR_DUMPPNG") && (bar->atags || bar->ctags) && dmg.n > 0) {
    cairo_surface_t *dumps = cairo_image_surface_create_for_data(
        (unsigned char *)pixman_image_get_data(bar->cache),
        CAIRO_FORMAT_ARGB32, bar->width, bar->height, bar->stride);
    cairo_surface_write_to_png(dumps, "/tmp/mangobar_bar.png");
    cairo_surface_destroy(dumps);
    fprintf(stderr, "DBG dumped atags=%x ctags=%x mtags=%x title='%s'\n",
            bar->atags, bar->ctags, bar->mtags, bar->title);
  }

  for (int r = 0; r < dmg.n; r++)
    dirty_add(&bar->dirty, dmg.x0[r], dmg.y0[r], dmg.x1[r], dmg.y1[r]);
  if (bar->dirty.n == 0) {
    IPC_LOG("[draw] %s unchanged\n", bar->name);
    return;
  }
  if (bar_commit(bar, &bar->dirty)) {
    bar->dirty.n = 0;
    bar->commit_pending = false;
    IPC_LOG("[draw] %s committed\n", bar->name);
  } else {
    bar->commit_pending = true;
    bar->redraw = true;
    IPC_LOG("[draw] %s deferred (buffers busy)\n", bar->name);
  }
}

static void layer_surface_configure(void *data,
                                    struct zwlr_layer_surface_v1 *surface,
                                    uint32_t serial, uint32_t w, uint32_t h) {
  Bar *bar = data;
  zwlr_layer_surface_v1_ack_configure(surface, serial);
  if (bar->configured && w == bar->logical_w && h == bar->logical_h)
    return;
  bar->logical_w = w;
  bar->logical_h = h;
  bar->width = w * (uint32_t)bar->scale;
  bar->height = h * (uint32_t)bar->scale;
  bar->stride = bar->width * 4;
  bar->bufsize = bar->stride * bar->height;
  bar->configured = true;
  draw_bar(bar);
}

static void layer_surface_closed(void *data,
                                 struct zwlr_layer_surface_v1 *surface) {
  // The surface can be closed on TTY switches without the compositor
  // exiting, so only socket failures end the event loop.
  IPC_LOG("[wl] layer surface closed\n");
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

static void wl_output_geometry(void *data, struct wl_output *output, int32_t x,
                               int32_t y, int32_t phys_w, int32_t phys_h,
                               int32_t subpixel, const char *make,
                               const char *model, int32_t transform) {
}

static void wl_output_mode(void *data, struct wl_output *output,
                           uint32_t flags, int32_t width, int32_t height,
                           int32_t refresh) {
}

static void wl_output_done(void *data, struct wl_output *output) {
}

static void wl_output_scale(void *data, struct wl_output *output,
                            int32_t factor) {
  Bar *bar = data;
  bar->wl_scale = factor > 0 ? factor : 1;
  int bscale = bar->profile ? bar->profile->config.buffer_scale : 1;
  if (bscale < 1)
    bscale = 1;
  int scale = bar->wl_scale * bscale;
  if (scale == bar->scale)
    return;
  bar->scale = scale;
  if (bar->configured) {
    bar->width = bar->logical_w * (uint32_t)scale;
    bar->height = bar->logical_h * (uint32_t)scale;
    bar->stride = bar->width * 4;
    bar->bufsize = bar->stride * bar->height;
    draw_bar(bar);
  }
}

static const struct wl_output_listener wl_output_listener = {
    .geometry = wl_output_geometry,
    .mode = wl_output_mode,
    .done = wl_output_done,
    .scale = wl_output_scale,
};

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile);

// Destroy the layer surface for a bar, if any.
static void bar_destroy_surface(Bar *bar) {
  if (touch_state.surface == bar->wl_surface)
    touch_state_reset();
  bar_clear_slots(bar);
  bar_free_layers(bar);
  bar_free_buffers(bar);
  bar->dirty.n = 0;
  bar->commit_pending = false;
  if (bar->layer_surface) {
    zwlr_layer_surface_v1_destroy(bar->layer_surface);
    bar->layer_surface = NULL;
  }
  if (bar->wl_surface) {
    wl_surface_destroy(bar->wl_surface);
    bar->wl_surface = NULL;
  }
  bar->configured = false;
  bar->active = false;
}

// Create the layer surface for a bar after its profile has been matched.
static void bar_create_surface(Bar *bar) {
  const MangoConfig *cfg = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  int bscale = cfg->buffer_scale > 0 ? cfg->buffer_scale : 1;
  uint32_t surface_h = rt->bar_h + (uint32_t)rt->bar_edge_margin;
  // The compositor may have reported wl_output.scale before the xdg-output
  // name arrived; keep that factor instead of starting over from 1.
  bar->scale = bar->wl_scale * bscale;
  bar->tag_count = cfg->tag_count;
  bar->height = surface_h * (uint32_t)bar->scale;
  bar->wl_surface = wl_compositor_create_surface(compositor);
  bar->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      layer_shell, bar->wl_surface, bar->wl_output, cfg->layer, "mangobar");
  zwlr_layer_surface_v1_add_listener(bar->layer_surface,
                                     &layer_surface_listener, bar);
  zwlr_layer_surface_v1_set_size(bar->layer_surface, 0, surface_h);
  uint32_t vertical_anchor =
      cfg->position == 1 ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                         : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP;
  zwlr_layer_surface_v1_set_anchor(bar->layer_surface,
                                   vertical_anchor |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_exclusive_zone(bar->layer_surface, surface_h);
  wl_surface_commit(bar->wl_surface);
  bar->active = true;
}

static void output_name_handler(void *data, struct zxdg_output_v1 *xdg_output,
                                const char *name) {
  Bar *bar = data;
  free(bar->name);
  bar->name = strdup(name);

  // Match a profile now that the stable output name is known.
  MangoConfigProfile *profile = NULL;
  MangoConfigMatch m = mango_config_set_match(&g_config_set, name, &profile);
  if (m == MANGO_CONFIG_MATCH_ENABLED && profile) {
    if (bar->active && bar->profile == profile)
      return; // repeated/unchanged name event; keep the running bar
    if (bar->active)
      bar_destroy_surface(bar); // output changed to another profile
    bar->profile = profile;
    bar->rt = &g_runtimes[profile - g_config_set.profiles];
    bar_create_surface(bar);
    profile_custom_force_refresh(profile);
  } else if (bar->active) {
    // The output stopped matching any profile: remove its bar.
    bar_destroy_surface(bar);
    bar->profile = NULL;
    bar->rt = NULL;
  } else {
    // Unmatched output: keep the listener record but no surface.
    bar->profile = NULL;
    bar->rt = NULL;
  }
}

static void output_logical_position(void *data,
                                    struct zxdg_output_v1 *xdg_output,
                                    int32_t x, int32_t y) {
  Bar *bar = data;
  bar->out_x = x;
  bar->out_y = y;
}

static void output_logical_size(void *data, struct zxdg_output_v1 *xdg_output,
                                int32_t width, int32_t height) {
  Bar *bar = data;
  bar->out_w = width;
  bar->out_h = height;
}

static void output_done(void *data, struct zxdg_output_v1 *xdg_output) {
}

static void output_description(void *data, struct zxdg_output_v1 *xdg_output,
                               const char *description) {
}

static const struct zxdg_output_v1_listener output_listener = {
    .name = output_name_handler,
    .logical_position = output_logical_position,
    .logical_size = output_logical_size,
    .done = output_done,
    .description = output_description,
};

static void seat_capabilities(void *data, struct wl_seat *wl_seat,
                              uint32_t capabilities) {
  bool has_pointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
  bool has_touch = capabilities & WL_SEAT_CAPABILITY_TOUCH;
  if (has_pointer && !pointer) {
    pointer = wl_seat_get_pointer(wl_seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
    cursor_shape_device_create();
  } else if (!has_pointer && pointer) {
    cursor_shape_device_destroy();
    wl_pointer_release(pointer);
    pointer = NULL;
  }
  if (has_touch && !touch) {
    touch = wl_seat_get_touch(wl_seat);
    wl_touch_add_listener(touch, &touch_listener, NULL);
  } else if (!has_touch && touch) {
    touch_state_reset();
    wl_touch_release(touch);
    touch = NULL;
  }
}

static void seat_name(void *data, struct wl_seat *wl_seat, const char *name) {
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void xdg_wm_base_ping(void *data, struct xdg_wm_base *base,
                             uint32_t serial) {
  xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener xdg_wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
  if (strcmp(interface, wl_compositor_interface.name) == 0)
    compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
  else if (strcmp(interface, wl_shm_interface.name) == 0)
    shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
    xdg_wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    xdg_wm_base_add_listener(xdg_wm_base, &xdg_wm_base_listener, NULL);
  }
  else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0)
    layer_shell =
        wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
  else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
    cursor_shape_manager =
        wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface,
                         1);
    if (pointer)
      cursor_shape_device_create();
  } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
    output_manager =
        wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 2);
    // wl_output may have been announced before the xdg-output manager.
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (!b->xdg_output) {
        b->xdg_output =
            zxdg_output_manager_v1_get_xdg_output(output_manager, b->wl_output);
        zxdg_output_v1_add_listener(b->xdg_output, &output_listener, b);
      }
    }
  }
  else if (strcmp(interface, wl_seat_interface.name) == 0) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
    wl_seat_add_listener(seat, &seat_listener, NULL);
  } else if (strcmp(interface, wl_output_interface.name) == 0) {
    // Defer surface creation until the xdg-output name arrives so the profile
    // can be matched first.
    Bar *bar = calloc(1, sizeof(Bar));
    bar->registry_name = name;
    bar->hover_tag = -1;
    bar->active = false;
    bar->wl_output = wl_registry_bind(registry, name, &wl_output_interface, 2);
    wl_output_add_listener(bar->wl_output, &wl_output_listener, bar);
    if (output_manager) {
      bar->xdg_output =
          zxdg_output_manager_v1_get_xdg_output(output_manager, bar->wl_output);
      zxdg_output_v1_add_listener(bar->xdg_output, &output_listener, bar);
    }
    bar->scale = 1;
    bar->wl_scale = 1;
    bar->tag_count = MANGOBAR_MAX_TAGS;
    wl_list_insert(&bar_list, &bar->link);
  }
}

// Called when the menu/popup state references an output that is going away.
static void menu_output_removed(struct wl_output *output);

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
  Bar *bar, *tmp;
  wl_list_for_each_safe(bar, tmp, &bar_list, link) {
    if (bar->registry_name != name)
      continue;
    // Clear pointer state referencing this bar.
    if (pointer_bar == bar)
      pointer_bar = NULL;
    menu_output_removed(bar->wl_output);
    // Destroy Wayland resources.
    bar_destroy_surface(bar);
    if (bar->xdg_output)
      zxdg_output_v1_destroy(bar->xdg_output);
    if (bar->wl_output)
      wl_output_destroy(bar->wl_output);
    wl_list_remove(&bar->link);
    free(bar->name);
    free(bar);
    return;
  }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static Bar *find_bar(const char *name) {
  Bar *b;
  wl_list_for_each(b, &bar_list,
                   link) if (b->name && strcmp(b->name, name) == 0) return b;
  return NULL;
}

static void update_bar_json(Bar *bar, cJSON *json) {
  cJSON *item;
  IPC_LOG("[ipc] update %s start\n", bar->name);
  if ((item = cJSON_GetObjectItem(json, "hide_clients")) && cJSON_IsNumber(item))
    bar->hideclients = item->valueint;
  if ((item = cJSON_GetObjectItem(json, "active")))
    bar->sel = cJSON_IsTrue(item);
  if ((item = cJSON_GetObjectItem(json, "layout_symbol")))
    strncpy(bar->layout, item->valuestring, sizeof(bar->layout) - 1);
  if ((item = cJSON_GetObjectItem(json, "tag_num")) && cJSON_IsNumber(item)) {
    int n = item->valueint;
    if (n >= 1 && n <= MANGOBAR_MAX_TAGS)
      bar->tag_count = n;
  }

  cJSON *client = cJSON_GetObjectItem(json, "active_client");
  if (client && !cJSON_IsNull(client)) {
    cJSON *t = cJSON_GetObjectItem(client, "title");
    cJSON *a = cJSON_GetObjectItem(client, "appid");
    const char *title_str = (t && cJSON_IsString(t)) ? t->valuestring : "";
    const char *appid_str = (a && cJSON_IsString(a)) ? a->valuestring : "";
    // Keep the full title; pixel limits are applied when the module text is
    // built and drawn (truncate_utf8_string only guards the buffer boundary).
    truncate_utf8_string(bar->title, title_str, sizeof(bar->title), 250);
    snprintf(bar->appid, sizeof(bar->appid), "%s", appid_str);
  } else {
    bar->title[0] = '\0';
    bar->appid[0] = '\0';
  }

  cJSON *tags = cJSON_GetObjectItem(json, "tags");
  if (tags && cJSON_IsArray(tags)) {
    bar->mtags = bar->ctags = bar->urg = 0;
    cJSON *tobj;
    cJSON_ArrayForEach(tobj, tags) {
      int idx = cJSON_GetObjectItem(tobj, "index")->valueint - 1;
      if (idx < 0 || idx >= bar->tag_count)
        continue;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_active")))
        bar->mtags |= 1 << idx;
      if (cJSON_IsTrue(cJSON_GetObjectItem(tobj, "is_urgent")))
        bar->urg |= 1 << idx;
      if (cJSON_GetObjectItem(tobj, "client_count")->valueint > 0)
        bar->ctags |= 1 << idx;
    }
  }

  // Parse active_tags into atags and overview_mode
  bar->atags = 0;
  bar->overview_mode = false; // default
  cJSON *active_tags = cJSON_GetObjectItem(json, "active_tags");
  if (active_tags && cJSON_IsArray(active_tags)) {
    int len = cJSON_GetArraySize(active_tags);
    if (len == 1) {
      cJSON *item0 = cJSON_GetArrayItem(active_tags, 0);
      if (cJSON_IsNumber(item0) && item0->valueint == 0) {
        bar->overview_mode = true;
      } else {
        int idx = item0->valueint - 1;
        if (idx >= 0 && idx < bar->tag_count)
          bar->atags |= (1 << idx);
      }
    } else {
      cJSON *elem;
      cJSON_ArrayForEach(elem, active_tags) {
        if (cJSON_IsNumber(elem)) {
          int idx = elem->valueint - 1;
          if (idx >= 0 && idx < bar->tag_count)
            bar->atags |= (1 << idx);
        }
      }
    }
  }

  bar->redraw = true;
  IPC_LOG("[ipc] update %s atags=%x ctags=%x mtags=%x title='%s'\n", bar->name,
          bar->atags, bar->ctags, bar->mtags, bar->title);
}

static void process_ipc_msg(const char *msg) {
  cJSON *json = cJSON_Parse(msg);
  if (!json) {
    IPC_LOG("[ipc] parse FAIL: %.100s\n", msg);
    return;
  }

  cJSON *monitors = cJSON_GetObjectItem(json, "monitors");
  if (monitors && cJSON_IsArray(monitors)) {
    IPC_LOG("[ipc] msg monitors=%d\n", cJSON_GetArraySize(monitors));
    cJSON *monitor;
    cJSON_ArrayForEach(monitor, monitors) {
      cJSON *name = cJSON_GetObjectItem(monitor, "name");
      if (cJSON_IsString(name)) {
        Bar *bar = find_bar(name->valuestring);
        if (bar)
          update_bar_json(bar, monitor);
      }
      cJSON *km = cJSON_GetObjectItem(monitor, "keymode");
      cJSON *kl = cJSON_GetObjectItem(monitor, "keyboardlayout");
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          strncpy(b->keymode, km->valuestring, sizeof(b->keymode) - 1);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  } else {
    cJSON *name = cJSON_GetObjectItem(json, "name");
    if (cJSON_IsString(name)) {
      Bar *bar = find_bar(name->valuestring);
      if (bar)
        update_bar_json(bar, json);
    }
    cJSON *km = cJSON_GetObjectItem(json, "keymode");
    cJSON *kl = cJSON_GetObjectItem(json, "keyboardlayout");
    if (km || kl) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) {
        if (km)
          strncpy(b->keymode, km->valuestring, sizeof(b->keymode) - 1);
        if (kl)
          keyboard_layout_update(&b->kb_layout, kl->valuestring);
        b->redraw = true;
      }
    }
  }
  cJSON_Delete(json);
}

static void process_ipc_data() {
  char *line = ipc_buf, *end;
  while ((end = memchr(line, '\n', ipc_buf_len - (line - ipc_buf)))) {
    *end = '\0';
    process_ipc_msg(line);
    line = end + 1;
  }
  size_t rem = ipc_buf_len - (line - ipc_buf);
  memmove(ipc_buf, line, rem);
  ipc_buf_len = rem;
}

static void ipc_connect() {
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[ipc] connect: MANGO_INSTANCE_SIGNATURE not set\n");
    return;
  }
  ipc_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (ipc_fd < 0) {
    IPC_LOG("[ipc] connect: socket failed\n");
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
  if (connect(ipc_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[ipc] connect: connect %s failed\n", path);
    close(ipc_fd);
    ipc_fd = -1;
    return;
  }
  fcntl(ipc_fd, F_SETFL, fcntl(ipc_fd, F_GETFL) | O_NONBLOCK);
  IPC_LOG("[ipc] connect ok fd=%d path=%s\n", ipc_fd, path);
}

static void ipc_subscribe(void) {
  if (ipc_fd < 0)
    return;
  const char *msg = "watch all-monitors\n";
  ssize_t n = send(ipc_fd, msg, strlen(msg), MSG_NOSIGNAL);
  IPC_LOG("[ipc] subscribe sent=%zd\n", n);
}

static void ipc_send_command(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  // Use a fresh connection for commands.
  const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
  if (!path) {
    IPC_LOG("[cmd] no socket path, cmd='%s'\n", buf);
    return;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    IPC_LOG("[cmd] socket failed, cmd='%s'\n", buf);
    return;
  }
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    IPC_LOG("[cmd] connect failed, cmd='%s'\n", buf);
    close(fd);
    return;
  }
  // Don't block the event loop: wait at most 200ms for the response
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  ssize_t sn = send(fd, buf, strlen(buf), MSG_NOSIGNAL);
  struct pollfd pfd = {.fd = fd, .events = POLLIN};
  int pr = poll(&pfd, 1, 200);
  char tmp[256];
  ssize_t rn, total = 0;
  if (pr > 0)
    while ((rn = recv(fd, tmp, sizeof(tmp), 0)) > 0)
      total += rn;
  else
    rn = pr;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 +
              (t1.tv_nsec - t0.tv_nsec) / 1e6;
  IPC_LOG("[cmd] '%s' sent=%zd poll=%d recv=%zd total=%d %.2fms\n", buf, sn,
          pr, rn, (int)total, ms);
  close(fd);
}

static void run_command(const char *cmd) {
  if (!cmd || !*cmd)
    return;
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, 0);
      dup2(devnull, 1);
      dup2(devnull, 2);
      if (devnull > 2)
        close(devnull);
    }
    // A Wayland bar must not force X11 toolkits onto spawned GUI apps
    // (e.g. GDK_BACKEND=x11 makes wlogout/satty fall back to XWayland).
    if (getenv("WAYLAND_DISPLAY")) {
      const char *gdk = getenv("GDK_BACKEND");
      if (gdk && strstr(gdk, "x11") && !strstr(gdk, "wayland"))
        unsetenv("GDK_BACKEND");
    }
    // Don't leak mangobar's sockets/pipes into GUI children.
#ifdef SYS_close_range
    syscall(SYS_close_range, 3, ~0U, 0);
#else
    for (int fd = 3; fd < 1024; fd++)
      close(fd);
#endif
    execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
    _exit(127);
  }
}

// ---------- Module actions ----------
static const MangoAction *find_action(const char *module) {
  for (int i = 0; i < g_cfg.action_count; i++)
    if (strcmp(g_cfg.actions[i].module, module) == 0)
      return &g_cfg.actions[i];
  return NULL;
}

// Per-module scroll debounce: scrolls inside the interval reset the timer,
// so a continuous scroll only triggers the first event.
static uint64_t now_ms(void);
#define MAX_SCROLL_TRACK 128
static char scroll_track_module[MAX_SCROLL_TRACK][32];
static uint64_t scroll_track_last[MAX_SCROLL_TRACK];
static int scroll_track_count;

static bool scroll_debounced(const char *module) {
  int interval = g_cfg.scroll_interval;
  const MangoAction *ma = find_action(module);
  if (ma && ma->scroll_interval >= 0)
    interval = ma->scroll_interval;
  if (interval <= 0)
    return false;
  uint64_t now = now_ms();
  for (int i = 0; i < scroll_track_count; i++) {
    if (strcmp(scroll_track_module[i], module) == 0) {
      bool blocked = now - scroll_track_last[i] < (uint64_t)interval;
      scroll_track_last[i] = now; // keep resetting while scrolling
      return blocked;
    }
  }
  if (scroll_track_count < MAX_SCROLL_TRACK) {
    snprintf(scroll_track_module[scroll_track_count], 32, "%s", module);
    scroll_track_last[scroll_track_count] = now;
    scroll_track_count++;
  }
  return false;
}

static void adjust_brightness_scroll(Bar *bar, int direction);
static void adjust_volume_scroll(Bar *bar, int direction);

static void handle_module_action(Bar *bar, const char *module, int tag,
                                 uint32_t button) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  // Left click toggles format-alt when the module defines one.
  int ai = alt_index(module);
  if (ai >= 0 && button == BTN_LEFT) {
    bar->alt_on[ai] = !bar->alt_on[ai];
    bar->redraw = true;
    IPC_LOG("[click] %s alt=%d\n", module, bar->alt_on[ai]);
    if (strcmp(module, "network") == 0)
      sys_refresh = true; // start/refresh speed sampling promptly
  }
  const MangoAction *ma = find_action(module);
  bool scroll = button == 4 || button == 5;
  bool custom_scroll =
      ma && (ma->scroll_up[0] != '\0' || ma->scroll_down[0] != '\0');
  if (scroll && !custom_scroll) {
    if (scroll_debounced(module))
      return;
    int direction = button == 4 ? 1 : -1;
    if (strcmp(module, "brightness") == 0)
      adjust_brightness_scroll(bar, direction);
    else if (strcmp(module, "volume") == 0)
      adjust_volume_scroll(bar, direction);
    return;
  }
  if (!ma)
    return;
  const char *cmd = NULL;
  if (button == 4)
    cmd = ma->scroll_up;
  else if (button == 5)
    cmd = ma->scroll_down;
  else if (button == BTN_LEFT)
    cmd = ma->left;
  else if (button == BTN_RIGHT)
    cmd = ma->right;
  else if (button == BTN_MIDDLE)
    cmd = ma->middle;
  if (!cmd)
    return;
  IPC_LOG("[click] module=%s tag=%d button=%u cmd='%s'\n", module, tag, button,
          cmd);
  if ((button == 4 || button == 5) && scroll_debounced(module))
    return;

  if (strcmp(module, "tags") == 0 && tag < 0) {
    // Overview button
    if (strcmp(cmd, "@view") == 0 || strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleoverview\n");
      return;
    }
  }

  if (tag >= 0 && strcmp(module, "tags") == 0) {
    if (strcmp(cmd, "@view") == 0) {
      ipc_send_command("dispatch view,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggle") == 0) {
      ipc_send_command("dispatch toggleview,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@tag") == 0) {
      ipc_send_command("dispatch tag,%d\n", tag + 1);
      return;
    }
    if (strcmp(cmd, "@toggletag") == 0) {
      ipc_send_command("dispatch toggletag,%d\n", tag + 1);
      return;
    }
  }
  if (strncmp(cmd, "@ipc:", 5) == 0) {
    ipc_send_command("%s\n", cmd + 5);
    return;
  }
  run_command(cmd);
  // Refresh immediately after brightness/volume changes
  if (strcmp(module, "brightness") == 0 || strcmp(module, "volume") == 0)
    sys_refresh = true;
}

static void menu_open(Bar *bar, MangobarTrayItem *item, double lx, double ly,
                      uint32_t serial);
static void tray_right_click(Bar *bar, double x, double y, uint32_t serial);

static double smooth_scroll_threshold_at(const Bar *bar, double x) {
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->hotspot_count; i++) {
    const Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      const MangoAction *ma = find_action(h->module);
      if (ma && ma->smooth_scroll_threshold > 0.0)
        return ma->smooth_scroll_threshold;
      break;
    }
  }
  return g_cfg.smooth_scroll_threshold;
}

static void dispatch_pointer_event(Bar *bar, double x, double y,
                                   uint32_t button, uint32_t serial) {
  if (!bar)
    return;
  if (bar->profile)
    g_cfg_ptr = &bar->profile->config;
  for (int i = 0; i < bar->tray_hotspot_count; i++) {
    TrayHotspot *h = &bar->tray_hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (button == BTN_RIGHT) {
        tray_right_click(bar, x, y, serial);
      } else {
        // Other clicks get global coordinates
        tray_handle_click(tray, h->item, bar->out_x + x, bar->out_y + y,
                          button);
      }
      return;
    }
  }
  for (int i = 0; i < bar->hotspot_count; i++) {
    Hotspot *h = &bar->hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      handle_module_action(bar, h->module, h->tag, button);
      return;
    }
  }
  handle_module_action(bar, "bar", -1, button);
}

// ---------- Tray DBusMenu popup ----------
#define MENU_PAD_H 10
#define MENU_PAD_V 4

typedef struct MenuSubmenu MenuSubmenu;
struct MenuSubmenu {
  MenuSubmenu *parent;
  MenuSubmenu *next;
  struct wl_surface *surface;
  struct xdg_surface *xdg_surface;
  struct xdg_popup *xdg_popup;
  uint32_t width, height; // logical size
  uint32_t buf_width, buf_height, stride, bufsize;
  int margin_left, margin_top; // absolute output position
  const MangobarMenuNode *node;
  int hover; // hovered row, -1 = none
  uint64_t hover_ms; // hover start time (ms) for delayed child open
  bool configured;
  bool opens_left; // keep the whole submenu chain on one side
};

typedef struct {
  MangobarMenu *menu;
  struct wl_surface *surface;
  struct xdg_surface *xdg_surface;
  struct xdg_popup *xdg_popup;
  int scale; // buffer scale of the output the menu is on
  uint32_t width, height; // logical size
  uint32_t buf_width, buf_height, stride, bufsize;
  int item_h;
  int font_height; // rendered menu font height
  int hover; // hovered row (incl. back row), -1 = none
  uint64_t hover_ms; // hover start time (ms) for delayed submenu open
  uint64_t outside_since; // time pointer left our surfaces; 0 = inside
  int lx, ly; // trigger position (output-local coords)
  int bar_h; // bar height (logical)
  int out_w, out_h; // output size for bounds clamping
  MangobarTrayItem *item; // associated tray item
  Bar *parent_bar;
  struct wl_output *output;
  int margin_left, margin_top; // main menu position in the output
  MenuSubmenu *submenus; // head of the active submenu chain
  // Pending open when the Menu property isn't loaded yet
  char pending_id[512];
  Bar *pending_bar;
  int pending_x, pending_y;
  uint32_t pending_serial;
  uint64_t pending_ms;
  uint32_t trigger_serial;
  bool configured;
  bool open;
} MenuPopup;
static MenuPopup popup;
static bool popup_pointer; // whether pointer is on the popup
static MenuSubmenu *pointer_submenu; // non-NULL when pointer is on a submenu

static void draw_menu_popup(void);
static void draw_submenu(MenuSubmenu *submenu);
static void menu_layout_cb(void *data);
static void submenu_close_all(void);
static void submenu_close_children(MenuSubmenu *parent);
static void submenu_open(MenuSubmenu *parent, const MangobarMenuNode *node);
static MenuSubmenu *menu_submenu_from_surface(struct wl_surface *surface);

static void menu_close(void) {
  if (!popup.open)
    return;
  if (touch_state.active &&
      (touch_state.target == TOUCH_TARGET_MENU ||
       touch_state.target == TOUCH_TARGET_SUBMENU))
    touch_state_reset();
  submenu_close_all();
  if (popup.xdg_popup)
    xdg_popup_destroy(popup.xdg_popup);
  if (popup.xdg_surface)
    xdg_surface_destroy(popup.xdg_surface);
  if (popup.surface)
    wl_surface_destroy(popup.surface);
  menu_destroy(popup.menu);
  memset(&popup, 0, sizeof(popup));
  popup_pointer = false;
  pointer_submenu = NULL;
}

static void menu_output_removed(struct wl_output *output) {
  if (popup.pending_bar && popup.pending_bar->wl_output == output) {
    popup.pending_id[0] = '\0';
    popup.pending_bar = NULL;
  }
  if (popup.open && popup.output == output)
    menu_close();
}

static uint64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

// Right-click a tray item: open menu, or queue a retry if not ready
static void tray_right_click(Bar *bar, double x, double y, uint32_t serial) {
  for (int i = 0; i < bar->tray_hotspot_count; i++) {
    TrayHotspot *h = &bar->tray_hotspots[i];
    if (x >= h->x1 && x < h->x2) {
      if (tray_item_has_menu(h->item)) {
        menu_open(bar, h->item, x, y, serial);
      } else {
        snprintf(popup.pending_id, sizeof(popup.pending_id), "%s",
                 tray_item_id(h->item));
        popup.pending_bar = bar;
        popup.pending_x = (int)x;
        popup.pending_y = (int)y;
        popup.pending_serial = serial;
        popup.pending_ms = now_ms();
        tray_refresh(tray);
      }
      return;
    }
  }
}

static MangobarTrayItem *find_tray_item(const char *id) {
  int count = 0;
  MangobarTrayItem **items = tray_visible_items(tray, &count);
  for (int i = 0; i < count; i++)
    if (strcmp(tray_item_id(items[i]), id) == 0)
      return items[i];
  return NULL;
}

static bool menu_node_has_children(const MangobarMenuNode *node) {
  return node && menu_node_visible_count(node) > 0;
}

static void update_menu_hover(double y) {
  int row = popup.item_h > 0 ? (int)(y / popup.item_h) : -1;
  int rows = menu_visible_count(popup.menu) +
             (menu_in_submenu(popup.menu) ? 1 : 0);
  if (row >= rows)
    row = -1;
  if (row != popup.hover) {
    popup.hover = row;
    popup.hover_ms = now_ms();
    const MangobarMenuNode *n =
        row >= 0 ? menu_visible_node(popup.menu, row) : NULL;
    if (!menu_node_has_children(n) ||
        (popup.submenus && popup.submenus->node != n)) {
      submenu_close_all();
    }
    if (popup.configured)
      draw_menu_popup();
  }
}

static void update_submenu_hover(MenuSubmenu *submenu, double y) {
  if (!submenu || !submenu->node)
    return;
  int row = popup.item_h > 0 ? (int)(y / popup.item_h) : -1;
  int vis = menu_node_visible_count(submenu->node);
  if (row >= vis)
    row = -1;
  if (row != submenu->hover) {
    submenu->hover = row;
    submenu->hover_ms = now_ms();
    const MangobarMenuNode *n =
        row >= 0 ? menu_node_visible_node(submenu->node, row) : NULL;
    if (!menu_node_has_children(n) || (submenu->next &&
                                      submenu->next->node != n))
      submenu_close_children(submenu);
    if (submenu->configured)
      draw_submenu(submenu);
  }
}

// Auto-open a submenu after hovering ~300ms
static void menu_hover_tick(void) {
  if (!popup.open || !popup_pointer || touch_state.active)
    return;
  MenuSubmenu *parent = pointer_submenu;
  int row = parent ? parent->hover : popup.hover;
  if (row < 0)
    return;
  const MangobarMenuNode *n =
      parent ? menu_node_visible_node(parent->node, row)
             : menu_visible_node(popup.menu, row);
  if (!menu_node_has_children(n))
    return;
  MenuSubmenu *child = parent ? parent->next : popup.submenus;
  if (child && child->node == n)
    return;
  uint64_t hover_ms = parent ? parent->hover_ms : popup.hover_ms;
  if (now_ms() - hover_ms < 300)
    return;
  submenu_open(parent, n);
}

static void menu_activate_row(int row) {
  const MangobarMenuNode *n = menu_visible_node(popup.menu, row);
  if (!n)
    return;
  if (menu_node_has_children(n)) {
    submenu_open(NULL, n);
    return;
  }
  if (!n->enabled)
    return;
  menu_activate(popup.menu, n, (uint32_t)now_ms());
  menu_close();
}

static void menu_activate_submenu_row(MenuSubmenu *submenu, int row) {
  if (!submenu)
    return;
  const MangobarMenuNode *n = menu_node_visible_node(submenu->node, row);
  if (!n)
    return;
  if (menu_node_has_children(n)) {
    submenu_open(submenu, n);
    return;
  }
  if (!n->enabled)
    return;
  menu_activate(popup.menu, n, (uint32_t)now_ms());
  menu_close();
}

// Build a Pango font from the fcft font string
static PangoFontDescription *build_menu_font(void) {
  PangoFontDescription *fd = pango_font_description_new();
  char fam[256] = "Sans";
  int size = 12;
  bool bold = false;
  const char *p = g_style_sheet.font_family[0] ? g_style_sheet.font_family
                                               : g_config_set.profiles[0].config.font;
  const char *colon = strchr(p, ':');
  if (colon) {
    size_t n = (size_t)(colon - p);
    if (n > 0 && n < sizeof(fam)) {
      memcpy(fam, p, n);
      fam[n] = '\0';
    }
    p = colon;
  } else {
    snprintf(fam, sizeof(fam), "%s", p);
    p = p + strlen(p);
  }
  while (*p) {
    if (*p == ':')
      p++;
    const char *eq = strchr(p, ':');
    size_t tlen = eq ? (size_t)(eq - p) : strlen(p);
    char tok[64];
    size_t tl = tlen < 63 ? tlen : 63;
    memcpy(tok, p, tl);
    tok[tl] = '\0';
    p += tlen;
    char *eqc = strchr(tok, '=');
    if (eqc) {
      *eqc = '\0';
      const char *k = tok;
      const char *v = eqc + 1;
      if (strcmp(k, "size") == 0)
        size = atoi(v);
      else if (strcmp(k, "style") == 0 || strcmp(k, "weight") == 0) {
        if (strcasestr(v, "bold"))
          bold = true;
      }
    }
  }
  if (g_style_sheet.menu_font_size > 0)
    size = g_style_sheet.menu_font_size;
  if (g_style_sheet.font_weight[0] &&
      strcasestr(g_style_sheet.font_weight, "bold"))
    bold = true;
  if (size <= 0)
    size = 12;
  pango_font_description_set_family(fd, fam);
  pango_font_description_set_size(fd, size * PANGO_SCALE);
  if (bold)
    pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  return fd;
}

static void menu_draw_text(cairo_t *cr, const char *text, double x, double y,
                           double r, double g, double b) {
  PangoLayout *layout = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(layout, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(layout, text, -1);
  cairo_set_source_rgb(cr, r, g, b);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
}

static int pango_text_width(const char *text);
static int pango_font_height(void);

#define MENU_INDICATOR_MIN_SIZE 14
#define MENU_INDICATOR_GAP 6

typedef enum {
  MENU_INDICATOR_NONE,
  MENU_INDICATOR_CHECKBOX,
  MENU_INDICATOR_RADIO,
} MenuIndicatorKind;

static MenuIndicatorKind menu_indicator_kind(const MangobarMenuNode *n) {
  if (!n)
    return MENU_INDICATOR_NONE;
  const char *tt = n->toggle_type ? n->toggle_type : n->type;
  if (!tt)
    return MENU_INDICATOR_NONE;
  if (strcmp(tt, "checkmark") == 0 || strcmp(tt, "toggle") == 0)
    return MENU_INDICATOR_CHECKBOX;
  if (strcmp(tt, "radio") == 0)
    return MENU_INDICATOR_RADIO;
  return MENU_INDICATOR_NONE;
}

static int menu_indicator_size(void) {
  if (popup.font_height > 0)
    return popup.font_height;
  int size = popup.item_h - 6;
  return size > MENU_INDICATOR_MIN_SIZE ? size : MENU_INDICATOR_MIN_SIZE;
}

static double menu_linear_channel(double c) {
  if (c <= 0.04045)
    return c / 12.92;
  return pow((c + 0.055) / 1.055, 2.4);
}

// Pick whichever of black or white has the higher WCAG contrast ratio.
static double menu_indicator_ink(double r, double g, double b) {
  double lum = 0.2126 * menu_linear_channel(r) +
               0.7152 * menu_linear_channel(g) +
               0.0722 * menu_linear_channel(b);
  double white_contrast = 1.05 / (lum + 0.05);
  double black_contrast = (lum + 0.05) / 0.05;
  return white_contrast >= black_contrast ? 1.0 : 0.0;
}

// Draw Waybar/GTK-style indicators directly: a borderless neutral box when
// unchecked, and the menu item hover color with a contrasting mark when
// checked.
static void menu_draw_indicator(cairo_t *cr, const MangobarMenuNode *n,
                                double x, double y, double hov_r,
                                double hov_g, double hov_b) {
  MenuIndicatorKind kind = menu_indicator_kind(n);
  if (kind == MENU_INDICATOR_NONE)
    return;

  double box = menu_indicator_size();
  double scale = box / 14.0;
  double cx = x + box / 2.0;
  double cy = y + 2 + box / 2.0;
  double ink = menu_indicator_ink(hov_r, hov_g, hov_b);
  cairo_save(cr);

  if (kind == MENU_INDICATOR_CHECKBOX) {
    cairo_rounded_rect(cr, cx - box / 2.0, cy - box / 2.0, box, box,
                       3 * scale);
    if (n->toggle_state > 0) {
      cairo_set_source_rgb(cr, hov_r, hov_g, hov_b);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, ink, ink, ink);
      cairo_set_line_width(cr, 1.75 * scale);
      cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
      cairo_move_to(cr, cx - 3.4 * scale, cy + 1.4 * scale);
      cairo_line_to(cr, cx - 0.8 * scale, cy + 4 * scale);
      cairo_line_to(cr, cx + 3.9 * scale, cy - 3.3 * scale);
      cairo_stroke(cr);
    } else if (n->toggle_state < 0) {
      cairo_set_source_rgb(cr, hov_r, hov_g, hov_b);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, ink, ink, ink);
      cairo_rounded_rect(cr, cx - 3.5 * scale, cy - scale, 7 * scale,
                         2 * scale, scale);
      cairo_fill(cr);
    } else {
      cairo_set_source_rgb(cr, 0.37, 0.37, 0.37);
      cairo_fill(cr);
    }
  } else {
    cairo_arc(cr, cx, cy, box / 2.0, 0, 2 * G_PI);
    if (n->toggle_state > 0) {
      cairo_set_source_rgb(cr, hov_r, hov_g, hov_b);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, ink, ink, ink);
      cairo_arc(cr, cx, cy, 3.25 * scale, 0, 2 * G_PI);
      cairo_fill(cr);
    } else if (n->toggle_state < 0) {
      cairo_set_source_rgb(cr, hov_r, hov_g, hov_b);
      cairo_fill(cr);
      cairo_set_source_rgb(cr, ink, ink, ink);
      cairo_rounded_rect(cr, cx - 3.5 * scale, cy - scale, 7 * scale,
                         2 * scale, scale);
      cairo_fill(cr);
    } else {
      cairo_set_source_rgb(cr, 0.37, 0.37, 0.37);
      cairo_fill(cr);
    }
  }
  cairo_restore(cr);
}

// Whether a menu item reserves an indicator column (stable layout when the
// state changes between checked/unchecked).
static int menu_indicator_gap(const MangobarMenuNode *n) {
  return menu_indicator_kind(n) == MENU_INDICATOR_NONE ? 0
                                                       : menu_indicator_size() +
                                                             MENU_INDICATOR_GAP;
}

static void argb_to_rgb(uint32_t c, double *r, double *g, double *b) {
  // Colors are stored as 0xRRGGBBAA (see hex_to_pixman)
  *r = ((c >> 24) & 0xff) / 255.0;
  *g = ((c >> 16) & 0xff) / 255.0;
  *b = ((c >> 8) & 0xff) / 255.0;
}

static void draw_menu_popup(void) {
  if (!popup.open || !popup.configured)
    return;
  int fd = allocate_shm_file(popup.bufsize);
  if (fd < 0)
    return;
  uint32_t *data = mmap(NULL, popup.bufsize, PROT_READ | PROT_WRITE, MAP_SHARED,
                        fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, popup.bufsize);
  struct wl_buffer *buf = wl_shm_pool_create_buffer(
      pool, 0, popup.buf_width, popup.buf_height, popup.stride,
      WL_SHM_FORMAT_ARGB8888);
  wl_buffer_add_listener(buf, &wl_buffer_listener, NULL);
  wl_shm_pool_destroy(pool);
  close(fd);

  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      (unsigned char *)data, CAIRO_FORMAT_ARGB32, popup.buf_width,
      popup.buf_height, popup.stride);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, popup.scale, popup.scale);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

  double rad = g_style_sheet.menu_radius > 0 ? g_style_sheet.menu_radius : 10;
  double bg_r, bg_g, bg_b, bd_r, bd_g, bd_b;
  double it_r, it_g, it_b, hov_r, hov_g, hov_b;
  double hovbg_r, hovbg_g, hovbg_b;
  if (g_style_sheet.menu.background_set)
    argb_to_rgb(g_style_sheet.menu.background, &bg_r, &bg_g, &bg_b);
  else {
    bg_r = 0.125;
    bg_g = 0.106;
    bg_b = 0.078;
  }
  if (g_style_sheet.menu.border_color_set)
    argb_to_rgb(g_style_sheet.menu.border_color, &bd_r, &bd_g, &bd_b);
  else {
    bd_r = 0.27;
    bd_g = 0.27;
    bd_b = 0.27;
  }
  if (g_style_sheet.menuitem.color_set)
    argb_to_rgb(g_style_sheet.menuitem.color, &it_r, &it_g, &it_b);
  else {
    it_r = 0.78;
    it_g = 0.54;
    it_b = 0.58;
  }
  if (g_style_sheet.menuitem_hover.color_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.color, &hov_r, &hov_g, &hov_b);
  else {
    hov_r = it_r;
    hov_g = it_g;
    hov_b = it_b;
  }
  if (g_style_sheet.menuitem_hover.background_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.background, &hovbg_r, &hovbg_g,
                &hovbg_b);
  else {
    hovbg_r = 0.23;
    hovbg_g = 0.17;
    hovbg_b = 0.16;
  }
  // Background (rounded)
  cairo_rounded_rect(cr, 0, 0, popup.width, popup.height, rad);
  cairo_set_source_rgb(cr, bg_r, bg_g, bg_b);
  cairo_fill(cr);
  // Border (rounded stroke)
  cairo_rounded_rect(cr, 0.5, 0.5, popup.width - 1, popup.height - 1, rad);
  cairo_set_source_rgb(cr, bd_r, bd_g, bd_b);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);

  double y = MENU_PAD_V;
  int vis = menu_visible_count(popup.menu);
  bool in_sub = menu_in_submenu(popup.menu);

  if (in_sub) {
    bool hov = popup.hover == 0;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, popup.width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgb(cr, hovbg_r, hovbg_g, hovbg_b);
      cairo_fill(cr);
    }
    menu_draw_text(cr, "← 返回", MENU_PAD_H, y + 2, hov ? hov_r : it_r,
                   hov ? hov_g : it_g, hov ? hov_b : it_b);
    y += popup.item_h;
  }
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    int row = in_sub ? i + 1 : i;
    bool hov = popup.hover == row;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, popup.width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgb(cr, hovbg_r, hovbg_g, hovbg_b);
      cairo_fill(cr);
    }
    const char *label = n->label ? n->label : "";
    double lr, lg, lb;
    if (n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = menu_indicator_gap(n);
    double tx = MENU_PAD_H + ig;
    menu_draw_indicator(cr, n, MENU_PAD_H, y, hovbg_r, hovbg_g, hovbg_b);
    menu_draw_text(cr, label, tx, y + 2, lr, lg, lb);
    if (menu_node_has_children(n)) {
      PangoLayout *l = pango_cairo_create_layout(cr);
      PangoFontDescription *fd = build_menu_font();
      pango_layout_set_font_description(l, fd);
      pango_font_description_free(fd);
      pango_layout_set_text(l, label, -1);
      int tw, th;
      pango_layout_get_pixel_size(l, &tw, &th);
      g_object_unref(l);
      menu_draw_text(cr, "▶", tx + tw + 8, y + 2, it_r, it_g, it_b);
    }
    y += popup.item_h;
  }

  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  munmap(data, popup.bufsize);

  wl_surface_attach(popup.surface, buf, 0, 0);
  wl_surface_damage_buffer(popup.surface, 0, 0, popup.buf_width,
                           popup.buf_height);
  wl_surface_commit(popup.surface);
}

static void popup_configure(void *data, struct xdg_popup *xdg_popup, int32_t x,
                            int32_t y, int32_t w, int32_t h) {
  if (!popup.open || popup.xdg_popup != xdg_popup)
    return;
  if (w > 0)
    popup.width = (uint32_t)w;
  if (h > 0)
    popup.height = (uint32_t)h;
}

static void popup_surface_configure(void *data, struct xdg_surface *surface,
                                    uint32_t serial) {
  xdg_surface_ack_configure(surface, serial);
  if (!popup.open || popup.xdg_surface != surface)
    return;
  uint32_t s = popup.scale > 0 ? (uint32_t)popup.scale : 1;
  popup.buf_width = popup.width * s;
  popup.buf_height = popup.height * s;
  popup.stride = popup.buf_width * 4;
  popup.bufsize = popup.stride * popup.buf_height;
  popup.configured = true;
  draw_menu_popup();
}

static void popup_done(void *data, struct xdg_popup *xdg_popup) {
  if (popup.open && popup.xdg_popup == xdg_popup)
    menu_close();
}

static const struct xdg_popup_listener popup_listener = {
    .configure = popup_configure,
    .popup_done = popup_done,
};

static const struct xdg_surface_listener popup_surface_listener = {
    .configure = popup_surface_configure,
};

// Measure text width with pango (matches menu drawing)
static int pango_text_width(const char *text) {
  if (!text || !*text)
    return 0;
  cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
  cairo_t *cr = cairo_create(cs);
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, text, -1);
  int w, h;
  pango_layout_get_pixel_size(l, &w, &h);
  g_object_unref(l);
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  return w;
}

static int pango_font_height(void) {
  cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
  cairo_t *cr = cairo_create(cs);
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = build_menu_font();
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, "Mg", -1);
  int w, h;
  pango_layout_get_pixel_size(l, &w, &h);
  g_object_unref(l);
  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  return h;
}

static struct xdg_positioner *menu_positioner(int x, int y, uint32_t w,
                                               uint32_t h, bool expand_up) {
  if (!xdg_wm_base)
    return NULL;
  struct xdg_positioner *positioner =
      xdg_wm_base_create_positioner(xdg_wm_base);
  if (!positioner)
    return NULL;
  xdg_positioner_set_size(positioner, (int32_t)w, (int32_t)h);
  xdg_positioner_set_anchor_rect(positioner, x, y, 1, 1);
  xdg_positioner_set_anchor(positioner, XDG_POSITIONER_ANCHOR_TOP_LEFT);
  xdg_positioner_set_gravity(
      positioner, expand_up ? XDG_POSITIONER_GRAVITY_TOP_RIGHT
                            : XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
  xdg_positioner_set_constraint_adjustment(
      positioner, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_NONE);
  return positioner;
}

static bool popup_create(void) {
  if (!popup.open || !popup.parent_bar ||
      !popup.parent_bar->layer_surface || !seat || !xdg_wm_base)
    return false;

  bool expand_up = popup.parent_bar->profile &&
                   popup.parent_bar->profile->config.position == 1;
  int anchor_y =
      expand_up ? 0
                : (popup.parent_bar->logical_h > 0
                       ? (int)popup.parent_bar->logical_h - 1
                       : 0);
  struct xdg_positioner *positioner = menu_positioner(
      popup.margin_left, anchor_y, popup.width, popup.height, expand_up);
  if (!positioner)
    return false;

  popup.surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(popup.surface, popup.scale);
  popup.xdg_surface =
      xdg_wm_base_get_xdg_surface(xdg_wm_base, popup.surface);
  xdg_surface_add_listener(popup.xdg_surface, &popup_surface_listener, NULL);
  popup.xdg_popup =
      xdg_surface_get_popup(popup.xdg_surface, NULL, positioner);
  xdg_popup_add_listener(popup.xdg_popup, &popup_listener, NULL);

  // A layer surface can be the parent of an xdg_popup. Grab the popup before
  // its initial commit so the compositor owns outside-click dismissal.
  zwlr_layer_surface_v1_get_popup(popup.parent_bar->layer_surface,
                                  popup.xdg_popup);
  xdg_popup_grab(popup.xdg_popup, seat, popup.trigger_serial);
  xdg_positioner_destroy(positioner);
  wl_surface_commit(popup.surface);
  return true;
}

// Called after GetLayout: compute size, clamp position, redraw
static void menu_layout_cb(void *data) {
  if (!popup.open || !popup.menu)
    return;
  int vis = menu_visible_count(popup.menu);
  if (vis <= 0) {
    // Menu not ready; refresh and close.
    if (tray)
      tray_refresh(tray);
    menu_close();
    return;
  }
  popup.font_height = pango_font_height();
  int item_h = font->ascent + font->descent + 6;
  if (item_h < popup.font_height + 6)
    item_h = popup.font_height + 6;
  if (item_h < 20)
    item_h = 20;
  popup.item_h = item_h;
  uint32_t w = MENU_PAD_H * 2 + 8;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_visible_node(popup.menu, i);
    if (n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + menu_indicator_gap(n) + MENU_PAD_H * 2 +
                 (menu_node_has_children(n) ? 20 : 8);
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  int rows = vis + (menu_in_submenu(popup.menu) ? 1 : 0);
  uint32_t h = (uint32_t)rows * item_h + MENU_PAD_V * 2;

  // Menu hugs the bar (no overlap), right-aligned to the click.
  int ml = popup.lx - (int)w;
  bool opens_up = popup.parent_bar && popup.parent_bar->profile &&
                  popup.parent_bar->profile->config.position == 1;
  int mt = opens_up
               ? (popup.out_h > 0
                      ? popup.out_h - popup.bar_h - (int)h
                      : 0)
               : popup.bar_h;
  if (mt < 0)
    mt = 0;
  if (ml < 0)
    ml = 0;
  if (popup.out_w > 0 && ml + (int)w > popup.out_w)
    ml = popup.out_w - (int)w;
  if (mt < 0)
    mt = 0;
  if (popup.out_h > 0 && mt + (int)h > popup.out_h)
    mt = popup.out_h - (int)h;
  popup.margin_left = ml;
  popup.margin_top = mt;
  popup.width = w;
  popup.height = h;
  IPC_LOG("[menu] layout bar_h=%d mt=%d ml=%d w=%u h=%u\n", popup.bar_h, mt,
          ml, w, h);
  if (!popup.surface && !popup_create())
    menu_close();
}

// ---------- Submenus (recursive side popups) ----------
static void submenu_destroy_tree(MenuSubmenu *submenu) {
  if (!submenu)
    return;
  // Destroy children before their parent xdg surface.
  submenu_destroy_tree(submenu->next);
  if (touch_state.active && touch_state.target == TOUCH_TARGET_SUBMENU &&
      touch_state.surface == submenu->surface)
    touch_state_reset();
  if (submenu->xdg_popup)
    xdg_popup_destroy(submenu->xdg_popup);
  if (submenu->xdg_surface)
    xdg_surface_destroy(submenu->xdg_surface);
  if (submenu->surface)
    wl_surface_destroy(submenu->surface);
  free(submenu);
}

static void submenu_close_children(MenuSubmenu *parent) {
  MenuSubmenu **link = parent ? &parent->next : &popup.submenus;
  MenuSubmenu *submenu = *link;
  *link = NULL;
  if (pointer_submenu) {
    for (MenuSubmenu *it = submenu; it; it = it->next) {
      if (pointer_submenu == it) {
        pointer_submenu = parent;
        break;
      }
    }
  }
  submenu_destroy_tree(submenu);
}

static void submenu_close_all(void) { submenu_close_children(NULL); }

static MenuSubmenu *menu_submenu_from_surface(struct wl_surface *surface) {
  if (!surface)
    return NULL;
  for (MenuSubmenu *submenu = popup.submenus; submenu;
       submenu = submenu->next)
    if (submenu->surface == surface)
      return submenu;
  return NULL;
}

static void draw_submenu(MenuSubmenu *submenu) {
  if (!submenu || !submenu->configured || !submenu->node)
    return;
  int fd = allocate_shm_file(submenu->bufsize);
  if (fd < 0)
    return;
  uint32_t *data = mmap(NULL, submenu->bufsize, PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    close(fd);
    return;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, submenu->bufsize);
  struct wl_buffer *buf = wl_shm_pool_create_buffer(
      pool, 0, submenu->buf_width, submenu->buf_height, submenu->stride,
      WL_SHM_FORMAT_ARGB8888);
  wl_buffer_add_listener(buf, &wl_buffer_listener, NULL);
  wl_shm_pool_destroy(pool);
  close(fd);

  cairo_surface_t *cs = cairo_image_surface_create_for_data(
      (unsigned char *)data, CAIRO_FORMAT_ARGB32, submenu->buf_width,
      submenu->buf_height, submenu->stride);
  cairo_t *cr = cairo_create(cs);
  cairo_scale(cr, popup.scale, popup.scale);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

  double rad = g_style_sheet.menu_radius > 0 ? g_style_sheet.menu_radius : 10;
  double bg_r, bg_g, bg_b, bd_r, bd_g, bd_b;
  double it_r, it_g, it_b, hov_r, hov_g, hov_b, hovbg_r, hovbg_g, hovbg_b;
  if (g_style_sheet.menu.background_set)
    argb_to_rgb(g_style_sheet.menu.background, &bg_r, &bg_g, &bg_b);
  else {
    bg_r = 0.125;
    bg_g = 0.106;
    bg_b = 0.078;
  }
  if (g_style_sheet.menu.border_color_set)
    argb_to_rgb(g_style_sheet.menu.border_color, &bd_r, &bd_g, &bd_b);
  else {
    bd_r = 0.27;
    bd_g = 0.27;
    bd_b = 0.27;
  }
  if (g_style_sheet.menuitem.color_set)
    argb_to_rgb(g_style_sheet.menuitem.color, &it_r, &it_g, &it_b);
  else {
    it_r = 0.78;
    it_g = 0.54;
    it_b = 0.58;
  }
  if (g_style_sheet.menuitem_hover.color_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.color, &hov_r, &hov_g, &hov_b);
  else {
    hov_r = it_r;
    hov_g = it_g;
    hov_b = it_b;
  }
  if (g_style_sheet.menuitem_hover.background_set)
    argb_to_rgb(g_style_sheet.menuitem_hover.background, &hovbg_r, &hovbg_g,
                &hovbg_b);
  else {
    hovbg_r = 0.23;
    hovbg_g = 0.17;
    hovbg_b = 0.16;
  }

  cairo_rounded_rect(cr, 0, 0, submenu->width, submenu->height, rad);
  cairo_set_source_rgb(cr, bg_r, bg_g, bg_b);
  cairo_fill(cr);
  cairo_rounded_rect(cr, 0.5, 0.5, submenu->width - 1, submenu->height - 1,
                     rad);
  cairo_set_source_rgb(cr, bd_r, bd_g, bd_b);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);

  int vis = menu_node_visible_count(submenu->node);
  double y = MENU_PAD_V;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(submenu->node, i);
    bool hov = submenu->hover == i;
    if (hov) {
      cairo_rounded_rect(cr, 1, y, submenu->width - 2, popup.item_h, rad - 2);
      cairo_set_source_rgb(cr, hovbg_r, hovbg_g, hovbg_b);
      cairo_fill(cr);
    }
    const char *label = n ? n->label : "";
    double lr, lg, lb;
    if (n && n->enabled) {
      lr = hov ? hov_r : it_r;
      lg = hov ? hov_g : it_g;
      lb = hov ? hov_b : it_b;
    } else {
      lr = lg = lb = 0.5;
    }
    int ig = menu_indicator_gap(n);
    double tx = MENU_PAD_H + ig;
    menu_draw_indicator(cr, n, MENU_PAD_H, y, hovbg_r, hovbg_g, hovbg_b);
    menu_draw_text(cr, label, tx, y + 2, lr, lg, lb);
    if (menu_node_has_children(n)) {
      PangoLayout *l = pango_cairo_create_layout(cr);
      PangoFontDescription *fd = build_menu_font();
      pango_layout_set_font_description(l, fd);
      pango_font_description_free(fd);
      pango_layout_set_text(l, label, -1);
      int tw, th;
      pango_layout_get_pixel_size(l, &tw, &th);
      g_object_unref(l);
      menu_draw_text(cr, "▶", tx + tw + 8, y + 2, lr, lg, lb);
    }
    y += popup.item_h;
  }

  cairo_destroy(cr);
  cairo_surface_destroy(cs);
  munmap(data, submenu->bufsize);

  wl_surface_attach(submenu->surface, buf, 0, 0);
  wl_surface_damage_buffer(submenu->surface, 0, 0, submenu->buf_width,
                           submenu->buf_height);
  wl_surface_commit(submenu->surface);
}

static void submenu_popup_configure(void *data, struct xdg_popup *xdg_popup,
                                    int32_t x, int32_t y, int32_t w, int32_t h) {
  MenuSubmenu *submenu = data;
  if (!popup.open || submenu->xdg_popup != xdg_popup)
    return;
  if (w > 0)
    submenu->width = (uint32_t)w;
  if (h > 0)
    submenu->height = (uint32_t)h;
}

static void submenu_surface_configure(void *data,
                                      struct xdg_surface *surface,
                                      uint32_t serial) {
  xdg_surface_ack_configure(surface, serial);
  MenuSubmenu *submenu = data;
  if (!popup.open || submenu->xdg_surface != surface)
    return;
  uint32_t s = popup.scale > 0 ? (uint32_t)popup.scale : 1;
  submenu->buf_width = submenu->width * s;
  submenu->buf_height = submenu->height * s;
  submenu->stride = submenu->buf_width * 4;
  submenu->bufsize = submenu->stride * submenu->buf_height;
  submenu->configured = true;
  draw_submenu(submenu);
}

static void submenu_popup_done(void *data, struct xdg_popup *xdg_popup) {
  MenuSubmenu *submenu = data;
  if (!popup.open || submenu->xdg_popup != xdg_popup)
    return;
  MenuSubmenu **link =
      submenu->parent ? &submenu->parent->next : &popup.submenus;
  if (*link == submenu)
    submenu_close_children(submenu->parent);
}

static const struct xdg_popup_listener submenu_popup_listener = {
    .configure = submenu_popup_configure,
    .popup_done = submenu_popup_done,
};

static const struct xdg_surface_listener submenu_surface_listener = {
    .configure = submenu_surface_configure,
};

static void submenu_open(MenuSubmenu *parent, const MangobarMenuNode *node) {
  if (!popup.open || !popup.xdg_popup || !node ||
      !menu_node_has_children(node))
    return;
  MenuSubmenu *existing = parent ? parent->next : popup.submenus;
  if (existing && existing->node == node)
    return;

  int vis = menu_node_visible_count(node);
  if (vis <= 0)
    return;
  uint32_t w = MENU_PAD_H * 2 + 8;
  for (int i = 0; i < vis; i++) {
    const MangobarMenuNode *n = menu_node_visible_node(node, i);
    if (n && n->label) {
      int tw = pango_text_width(n->label);
      int need = tw + menu_indicator_gap(n) + MENU_PAD_H * 2 +
                 (menu_node_has_children(n) ? 20 : 8);
      if (need > (int)w)
        w = (uint32_t)need;
    }
  }
  uint32_t h = (uint32_t)vis * popup.item_h + MENU_PAD_V * 2;

  int parent_left = parent ? parent->margin_left : popup.margin_left;
  int parent_top = parent ? parent->margin_top : popup.margin_top;
  uint32_t parent_width = parent ? parent->width : popup.width;
  int parent_row = parent ? parent->hover : popup.hover;
  struct xdg_surface *parent_surface =
      parent ? parent->xdg_surface : popup.xdg_surface;

  bool opens_left =
      parent ? parent->opens_left
             : popup.out_w > 0 &&
                   parent_left + (int)parent_width + 4 + (int)w >
                       popup.out_w;
  int ml =
      opens_left ? parent_left - (int)w - 4
                 : parent_left + (int)parent_width + 4;
  int mt = parent_top + MENU_PAD_V +
           (parent_row >= 0 ? parent_row : 0) * popup.item_h;
  if (popup.out_w > 0) {
    if (ml + (int)w > popup.out_w)
      ml = popup.out_w - (int)w;
    if (ml < 0)
      ml = 0;
  }
  if (popup.out_h > 0 && mt + (int)h > popup.out_h) {
    mt = popup.out_h - (int)h - 8;
    if (mt < 0)
      mt = 0;
  }

  struct xdg_positioner *positioner =
      menu_positioner(ml - parent_left, mt - parent_top, w, h, false);
  if (!positioner)
    return;

  MenuSubmenu *submenu = calloc(1, sizeof(*submenu));
  if (!submenu) {
    xdg_positioner_destroy(positioner);
    return;
  }

  submenu_close_children(parent);
  submenu->parent = parent;
  submenu->node = node;
  submenu->hover = -1;
  submenu->width = w;
  submenu->height = h;
  submenu->margin_left = ml;
  submenu->margin_top = mt;
  submenu->opens_left = opens_left;
  if (parent)
    parent->next = submenu;
  else
    popup.submenus = submenu;

  submenu->surface = wl_compositor_create_surface(compositor);
  wl_surface_set_buffer_scale(submenu->surface, popup.scale);
  submenu->xdg_surface =
      xdg_wm_base_get_xdg_surface(xdg_wm_base, submenu->surface);
  xdg_surface_add_listener(submenu->xdg_surface, &submenu_surface_listener,
                           submenu);
  submenu->xdg_popup = xdg_surface_get_popup(
      submenu->xdg_surface, parent_surface, positioner);
  xdg_popup_add_listener(submenu->xdg_popup, &submenu_popup_listener, submenu);
  xdg_positioner_destroy(positioner);
  wl_surface_commit(submenu->surface);
}

static void menu_open(Bar *bar, MangobarTrayItem *item, double lx, double ly,
                      uint32_t serial) {
  menu_close();
  const char *svc = tray_item_service(item);
  const char *mp = tray_item_menu_path(item);
  if (!svc || !mp || !*mp)
    return;
  sd_bus *bus = (sd_bus *)tray_get_bus(tray);
  if (!bus)
    return;
  popup.menu = menu_init(bus, svc, mp, menu_layout_cb, NULL);
  if (!popup.menu)
    return;
  popup.pending_id[0] = '\0';
  popup.pending_bar = NULL;
  popup.parent_bar = bar;
  popup.output = bar->wl_output;
  popup.scale = bar->scale > 0 ? bar->scale : 1;
  popup.trigger_serial = serial;
  // Record position / output size for layout clamping
  popup.lx = (int)lx;
  popup.ly = (int)ly;
  popup.bar_h = bar->height / (popup.scale > 0 ? popup.scale : 1);
  popup.out_w = bar->out_w;
  popup.out_h = bar->out_h;
  IPC_LOG("[menu] open bar_height=%u bar_h=%d lx=%d ly=%d out=%dx%d\n",
          bar->height, popup.bar_h, popup.lx, popup.ly, popup.out_w,
          popup.out_h);
  popup.open = true;
  popup.hover = -1;
  popup.configured = false;
  popup.item = item;
  menu_refresh(popup.menu);
}

// ---------- Pointer input ----------
static void cursor_shape_device_create(void) {
  if (!cursor_shape_manager || !pointer)
    return;
  cursor_shape_device_destroy();
  cursor_shape_device =
      wp_cursor_shape_manager_v1_get_pointer(cursor_shape_manager, pointer);
}

static void cursor_shape_device_destroy(void) {
  if (!cursor_shape_device)
    return;
  wp_cursor_shape_device_v1_destroy(cursor_shape_device);
  cursor_shape_device = NULL;
}

static void wl_pointer_enter(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface,
                             wl_fixed_t surface_x, wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (popup.open) {
    if (surface == popup.surface) {
      popup_pointer = true;
      pointer_submenu = NULL;
      popup.outside_since = 0;
      update_menu_hover(pointer_y);
    } else if ((pointer_submenu = menu_submenu_from_surface(surface))) {
      popup_pointer = true;
      popup.outside_since = 0;
      update_submenu_hover(pointer_submenu, pointer_y);
    } else {
      // Moving to the bar keeps it open; other windows count as outside
      bool is_bar = false;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
        is_bar = true;
        break;
      }
      if (is_bar) {
        popup_pointer = false;
        pointer_submenu = NULL;
        popup.outside_since = 0;
      } else {
        menu_close();
      }
    }
  } else {
    popup_pointer = false;
    pointer_submenu = NULL;
  }
  Bar *b;
  wl_list_for_each(b, &bar_list, link) if (b->wl_surface == surface) {
    pointer_bar = b;
    break;
  }
  if (cursor_shape_device)
    wp_cursor_shape_device_v1_set_shape(
        cursor_shape_device, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void wl_pointer_leave(void *data, struct wl_pointer *wl_pointer,
                             uint32_t serial, struct wl_surface *surface) {
  if (popup.open) {
    // Pointer left our surfaces; close after the outside threshold.
    popup.outside_since = now_ms();
    popup_pointer = false;
    pointer_submenu = NULL;
  }
  // Scrolling state only makes sense while the pointer is on the bar. Drop
  // any unconsumed distance so re-entering cannot fire stale scroll actions.
  memset(axis_smooth_remainder, 0, sizeof(axis_smooth_remainder));
  frame_has_axis = false;
  axis_stop_mask = 0;
  if (pointer_bar) {
    pointer_bar->hover_tag = -1;
    pointer_bar->redraw = true;
  }
  pointer_bar = NULL;
}

static void wl_pointer_motion(void *data, struct wl_pointer *wl_pointer,
                              uint32_t time, wl_fixed_t surface_x,
                              wl_fixed_t surface_y) {
  pointer_x = wl_fixed_to_double(surface_x);
  pointer_y = wl_fixed_to_double(surface_y);
  if (pointer_bar) {
    int hover = -1;
    for (int i = 0; i < pointer_bar->hotspot_count; i++) {
      const Hotspot *h = &pointer_bar->hotspots[i];
      if (pointer_x >= h->x1 && pointer_x < h->x2 &&
          strcmp(h->module, "tags") == 0 && h->tag >= 0) {
        hover = h->tag;
        break;
      }
    }
    if (hover != pointer_bar->hover_tag) {
      pointer_bar->hover_tag = hover;
      pointer_bar->redraw = true;
    }
  }
  if (popup_pointer && pointer_submenu) {
    update_submenu_hover(pointer_submenu, pointer_y);
  } else if (popup_pointer) {
    update_menu_hover(pointer_y);
  }
}

static void wl_pointer_button(void *data, struct wl_pointer *wl_pointer,
                              uint32_t serial, uint32_t time, uint32_t button,
                              uint32_t state) {
  if (state != WL_POINTER_BUTTON_STATE_PRESSED)
    return;
  IPC_LOG("[pointer] button=%u x=%.1f y=%.1f bar=%s popup=%d\n", button,
          pointer_x, pointer_y, pointer_bar ? pointer_bar->name : "-",
          popup.open);
  if (popup.open) {
    if (popup_pointer && pointer_submenu) {
      menu_activate_submenu_row(pointer_submenu, pointer_submenu->hover);
    } else if (popup_pointer) {
      menu_activate_row(popup.hover);
    } else {
      menu_close();
      // Right-click a tray item: close old menu, open the new one
      if (pointer_bar && button == BTN_RIGHT)
        tray_right_click(pointer_bar, pointer_x, pointer_y, serial);
    }
    return;
  }
  if (pointer_bar)
    dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, button, serial);
}

static void wl_pointer_axis(void *data, struct wl_pointer *wl_pointer,
                            uint32_t time, uint32_t axis, wl_fixed_t value) {
  if (axis < 2) {
    axis_value[axis] += value;
    frame_has_axis = true;
  }
}

static void wl_pointer_axis_discrete(void *data, struct wl_pointer *wl_pointer,
                                     uint32_t axis, int32_t discrete) {
  // discrete sign is the scroll direction (positive = down/right)
  if (axis < 2)
    axis_steps[axis] += discrete;
}

static void wl_pointer_frame(void *data, struct wl_pointer *wl_pointer) {
  // Axis events can arrive after the pointer left the bar. They do not belong
  // to a hotspot, so discard this frame without contaminating a later one.
  if (!pointer_bar) {
    memset(axis_steps, 0, sizeof(axis_steps));
    memset(axis_value, 0, sizeof(axis_value));
    frame_has_axis = false;
    axis_stop_mask = 0;
    return;
  }

  // Only frames that actually carried axis events may touch the smooth
  // remainder; motion, button and enter frames must not drain it.
  bool has_axis = frame_has_axis;
  frame_has_axis = false;

  double threshold = smooth_scroll_threshold_at(pointer_bar, pointer_x);

  for (int a = 0; a < 2; a++) {
    int steps = axis_steps[a];
    int n = 0;
    int dir = 0; // -1=up/left, 1=down/right

    // Mouse wheels supply a discrete count alongside their continuous value.
    // Prefer that exact count and do not fold its companion value into the
    // smooth-scroll remainder.
    if (steps != 0) {
      dir = steps < 0 ? -1 : 1;
      n = abs(steps);
    } else if (has_axis) {
      axis_smooth_remainder[a] += wl_fixed_to_double(axis_value[a]);
      double remainder = axis_smooth_remainder[a];
      if (remainder != 0.0) {
        dir = remainder < 0.0 ? -1 : 1;
        n = (int)(fabs(remainder) / threshold);
      }
    }

    // Limit a single Wayland frame, but retain any additional distance for
    // subsequent frames instead of dropping it.
    if (n > 4)
      n = 4;
    if (has_axis && steps == 0 && n > 0)
      axis_smooth_remainder[a] -=
          dir * n * threshold;

    if (pointer_bar && n > 0 && dir != 0) {
      for (int i = 0; i < n; i++) {
        uint32_t btn = (a == 0) ? (dir < 0 ? 4 : 5) : (dir < 0 ? 6 : 7);
        dispatch_pointer_event(pointer_bar, pointer_x, pointer_y, btn, 0);
      }
    }

    // axis_* values describe only this wl_pointer.frame. The smooth remainder
    // above is intentionally persistent and is consumed one threshold at a
    // time.
    axis_steps[a] = 0;
    axis_value[a] = 0;
  }

  // The compositor reports the end of a continuous gesture (e.g. fingers
  // lifted) with axis_stop, which arrives before this frame. Drop whatever
  // distance the last frame could not consume; it must not fire stale scrolls
  // after the gesture is over.
  for (int a = 0; a < 2; a++)
    if (axis_stop_mask & (1u << a))
      axis_smooth_remainder[a] = 0.0;
  axis_stop_mask = 0;
}

static void wl_pointer_axis_source(void *data, struct wl_pointer *wl_pointer,
                                   uint32_t axis_source) {
}

static void wl_pointer_axis_stop(void *data, struct wl_pointer *wl_pointer,
                                 uint32_t time, uint32_t axis) {
  if (axis < 2)
    axis_stop_mask |= 1u << axis;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = wl_pointer_enter,
    .leave = wl_pointer_leave,
    .motion = wl_pointer_motion,
    .button = wl_pointer_button,
    .axis = wl_pointer_axis,
    .frame = wl_pointer_frame,
    .axis_source = wl_pointer_axis_source,
    .axis_stop = wl_pointer_axis_stop,
    .axis_discrete = wl_pointer_axis_discrete,
};

// ---------- Touch input ----------
#define TOUCH_TAP_SLOP 16.0

static Bar *bar_for_surface(struct wl_surface *surface) {
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) if (bar->wl_surface == surface)
      return bar;
  return NULL;
}

static TouchTarget touch_target_at(struct wl_surface *surface, Bar **bar) {
  *bar = NULL;
  if (!surface)
    return TOUCH_TARGET_NONE;
  if (popup.open) {
    if (surface == popup.surface)
      return TOUCH_TARGET_MENU;
    if (menu_submenu_from_surface(surface))
      return TOUCH_TARGET_SUBMENU;
  }
  *bar = bar_for_surface(surface);
  return *bar ? TOUCH_TARGET_BAR : TOUCH_TARGET_NONE;
}

static void touch_activate_tap(void) {
  switch (touch_state.target) {
  case TOUCH_TARGET_BAR:
    // A tap while a tray menu is open dismisses it, matching a left click.
    if (touch_state.dismiss_menu || popup.open)
      menu_close();
    else if (touch_state.bar)
      dispatch_pointer_event(touch_state.bar, touch_state.last_x,
                             touch_state.last_y, BTN_LEFT,
                             touch_state.serial);
    break;
  case TOUCH_TARGET_MENU:
    if (popup.open && touch_state.surface == popup.surface) {
      update_menu_hover(touch_state.last_y);
      if (popup.hover >= 0)
        menu_activate_row(popup.hover);
    }
    break;
  case TOUCH_TARGET_SUBMENU:
    if (popup.open) {
      MenuSubmenu *submenu =
          menu_submenu_from_surface(touch_state.surface);
      if (submenu) {
        update_submenu_hover(submenu, touch_state.last_y);
        if (submenu->hover >= 0)
          menu_activate_submenu_row(submenu, submenu->hover);
      }
    }
    break;
  case TOUCH_TARGET_NONE:
    break;
  }
}

static void wl_touch_down(void *data, struct wl_touch *wl_touch,
                          uint32_t serial, uint32_t time,
                          struct wl_surface *surface, int32_t id,
                          wl_fixed_t surface_x, wl_fixed_t surface_y) {
  if (touch_state.active) {
    IPC_LOG("[touch] down id=%d ignored while id=%d is active\n", id,
            touch_state.id);
    return;
  }
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  Bar *bar = NULL;
  TouchTarget target = touch_target_at(surface, &bar);
  touch_state.active = true;
  touch_state.id = id;
  touch_state.serial = serial;
  touch_state.surface = surface;
  touch_state.bar = bar;
  touch_state.target = target;
  touch_state.down_x = touch_state.last_x = x;
  touch_state.down_y = touch_state.last_y = y;
  touch_state.dismiss_menu = target == TOUCH_TARGET_BAR && popup.open;
  touch_state.moved = false;
  IPC_LOG("[touch] down id=%d x=%.1f y=%.1f bar=%s target=%d\n", id, x, y,
          bar ? bar->name : "-", target);
  if (target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (target == TOUCH_TARGET_SUBMENU) {
    MenuSubmenu *submenu = menu_submenu_from_surface(surface);
    if (submenu)
      update_submenu_hover(submenu, y);
  }
}

static void wl_touch_up(void *data, struct wl_touch *wl_touch,
                        uint32_t serial, uint32_t time, int32_t id) {
  if (!touch_state.active || touch_state.id != id)
    return;
  IPC_LOG("[touch] up id=%d x=%.1f y=%.1f target=%d moved=%d\n", id,
          touch_state.last_x, touch_state.last_y, touch_state.target,
          touch_state.moved);
  if (!touch_state.moved)
    touch_activate_tap();
  touch_state_reset();
}

static void wl_touch_motion(void *data, struct wl_touch *wl_touch,
                            uint32_t time, int32_t id, wl_fixed_t surface_x,
                            wl_fixed_t surface_y) {
  if (!touch_state.active || touch_state.id != id)
    return;
  double x = wl_fixed_to_double(surface_x);
  double y = wl_fixed_to_double(surface_y);
  double dx = x - touch_state.down_x;
  double dy = y - touch_state.down_y;
  touch_state.last_x = x;
  touch_state.last_y = y;
  if (dx * dx + dy * dy > TOUCH_TAP_SLOP * TOUCH_TAP_SLOP) {
    touch_state.moved = true;
    return;
  }
  if (touch_state.target == TOUCH_TARGET_MENU)
    update_menu_hover(y);
  else if (touch_state.target == TOUCH_TARGET_SUBMENU) {
    MenuSubmenu *submenu =
        menu_submenu_from_surface(touch_state.surface);
    if (submenu)
      update_submenu_hover(submenu, y);
  }
}

static void wl_touch_frame(void *data, struct wl_touch *wl_touch) {
}

static void wl_touch_cancel(void *data, struct wl_touch *wl_touch) {
  if (touch_state.active)
    IPC_LOG("[touch] cancel id=%d target=%d\n", touch_state.id,
            touch_state.target);
  touch_state_reset();
}

static void wl_touch_shape(void *data, struct wl_touch *wl_touch, int32_t id,
                           wl_fixed_t major, wl_fixed_t minor) {
}

static void wl_touch_orientation(void *data, struct wl_touch *wl_touch,
                                 int32_t id, wl_fixed_t orientation) {
}

static const struct wl_touch_listener touch_listener = {
    .down = wl_touch_down,
    .up = wl_touch_up,
    .motion = wl_touch_motion,
    .frame = wl_touch_frame,
    .cancel = wl_touch_cancel,
    .shape = wl_touch_shape,
    .orientation = wl_touch_orientation,
};

// ---------- System info (CPU / mem / backlight / volume / time) ----------
static int cpu_prev_total, cpu_prev_idle;
static uint64_t last_cpu_ms;

static void update_brightness() {
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    if (!bar->profile || !bar->rt)
      continue;
    ProfileRuntime *rt = bar->rt;
    const MangoConfig *cfg = &bar->profile->config;
    if (!rt->brightness_dev_init) {
      rt->brightness_dev_init = true;
      if (cfg->brightness_dev[0]) {
        snprintf(rt->brightness_dev, sizeof(rt->brightness_dev), "%.63s",
                 cfg->brightness_dev);
      } else {
        DIR *d = opendir("/sys/class/backlight");
        if (d) {
          struct dirent *e;
          while ((e = readdir(d))) {
            if (e->d_name[0] == '.')
              continue;
            char mb[512];
            snprintf(mb, sizeof(mb), "/sys/class/backlight/%s/max_brightness",
                     e->d_name);
            struct stat st;
            if (stat(mb, &st) == 0) {
              snprintf(rt->brightness_dev, sizeof(rt->brightness_dev),
                       "%.63s", e->d_name);
              break;
            }
          }
          closedir(d);
        }
      }
    }
    if (!rt->brightness_dev[0])
      continue;
    char p[256], mp[256];
    snprintf(p, sizeof(p), "/sys/class/backlight/%s/brightness",
             rt->brightness_dev);
    snprintf(mp, sizeof(mp), "/sys/class/backlight/%s/max_brightness",
             rt->brightness_dev);
    long b = 0, mb = 0;
    FILE *f = fopen(p, "r");
    if (f) {
      if (fscanf(f, "%ld", &b) != 1)
        b = 0;
      fclose(f);
    }
    FILE *f2 = fopen(mp, "r");
    if (f2) {
      if (fscanf(f2, "%ld", &mb) != 1)
        mb = 0;
      fclose(f2);
    }
    bar->brightness_pct = mb ? (int)(b * 100 / mb) : 0;
  }
}

static void update_network(void);

// Create the udev monitor for backlight and network changes (called once).
static void udev_init(void) {
  if (g_udev)
    return;
  g_udev = udev_new();
  if (!g_udev)
    return;
  g_udev_mon = udev_monitor_new_from_netlink(g_udev, "udev");
  if (!g_udev_mon) {
    udev_unref(g_udev);
    g_udev = NULL;
    return;
  }
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "backlight",
                                                  NULL);
  udev_monitor_filter_add_match_subsystem_devtype(g_udev_mon, "net", NULL);
  udev_monitor_enable_receiving(g_udev_mon);
  g_udev_fd = udev_monitor_get_fd(g_udev_mon);
}

// Handle a uevent: backlight changes mark the module dirty, network changes
// re-detect the active interface and redraw right away.
static void udev_dispatch(void) {
  if (!g_udev_mon)
    return;
  struct udev_device *dev = udev_monitor_receive_device(g_udev_mon);
  if (!dev)
    return;
  const char *action = udev_device_get_action(dev);
  const char *sysname = udev_device_get_sysname(dev);
  const char *subsys = udev_device_get_subsystem(dev);
  if (subsys && strcmp(subsys, "net") == 0) {
    update_network();
    Bar *b;
    wl_list_for_each(b, &bar_list, link) b->redraw = true;
  } else if (action && strcmp(action, "change") == 0 && sysname) {
    for (size_t i = 0; i < g_config_set.count; i++) {
      const MangoConfig *cfg = &g_config_set.profiles[i].config;
      if (!cfg->brightness_dev[0] ||
          strcmp(sysname, cfg->brightness_dev) == 0) {
        brightness_dirty = true;
        break;
      }
    }
  }
  udev_device_unref(dev);
}

// Network interface kind, mirroring the state classes exposed to CSS.
enum {
  NET_KIND_UNKNOWN = 0,
  NET_KIND_ETHERNET = 1,
  NET_KIND_WIFI = 2,
};

// True when the link is up (carrier present and the interface is running).
static bool iface_operstate_up(const char *ifn) {
  char p[512], st[16];
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/operstate", ifn);
  FILE *f = fopen(p, "r");
  if (!f)
    return false;
  bool up = fscanf(f, "%15s", st) == 1 && strcmp(st, "up") == 0;
  fclose(f);
  return up;
}

// Wireless interfaces expose a "wireless" (or "phy80211") sysfs node; fall
// back to the usual predictable interface-name prefixes when sysfs is absent.
static bool iface_is_wireless(const char *ifn) {
  char p[512];
  struct stat sb;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/wireless", ifn);
  if (stat(p, &sb) == 0)
    return true;
  snprintf(p, sizeof(p), "/sys/class/net/%.240s/phy80211", ifn);
  if (stat(p, &sb) == 0)
    return true;
  return strncmp(ifn, "wl", 2) == 0 || strstr(ifn, "wlan") ||
         strstr(ifn, "wifi");
}

// Read the SSID and signal level (dBm) of an associated wireless interface via
// the legacy wireless extensions ioctls. Leaves the SSID empty and *dbm at 0
// on wired links or when the driver has no WEXT support.
static void iface_wifi_info(const char *ifn, char *ssid, size_t ssidsz,
                            int *dbm) {
  if (ssid && ssidsz)
    ssid[0] = '\0';
  if (dbm)
    *dbm = 0;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct iwreq wrq;

  if (ssid && ssidsz) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    char buf[IW_ESSID_MAX_SIZE + 1];
    memset(buf, 0, sizeof(buf));
    wrq.u.essid.pointer = buf;
    wrq.u.essid.length = IW_ESSID_MAX_SIZE;
    wrq.u.essid.flags = 0;
    if (ioctl(fd, SIOCGIWESSID, &wrq) == 0) {
      size_t n = wrq.u.essid.length;
      if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
      buf[n] = '\0';
      snprintf(ssid, ssidsz, "%s", buf);
    }
  }

  if (dbm) {
    memset(&wrq, 0, sizeof(wrq));
    snprintf(wrq.ifr_ifrn.ifrn_name, sizeof(wrq.ifr_ifrn.ifrn_name), "%s", ifn);
    struct iw_statistics stats;
    memset(&stats, 0, sizeof(stats));
    wrq.u.data.pointer = &stats;
    wrq.u.data.length = sizeof(stats);
    if (ioctl(fd, SIOCGIWSTATS, &wrq) == 0) {
      if (stats.qual.updated & IW_QUAL_DBM)
        *dbm = (signed char)stats.qual.level;
      else if ((signed char)stats.qual.level < 0)
        // Level not flagged as dBm but is negative, so treat it as dBm.
        *dbm = (signed char)stats.qual.level;
      else
        // Quality-only drivers: map the 0-100 quality onto -100..-50 dBm.
        *dbm = -100 + stats.qual.qual / 2;
    }
  }
  close(fd);
}

// IPv4 address currently assigned to the interface, as a dotted quad
// (e.g. 192.168.1.10). Empty string when the interface has no IPv4 address.
static void iface_ipaddr(const char *ifn, char *out, size_t outsz) {
  if (out && outsz)
    out[0] = '\0';
  if (!ifn || !*ifn || !out || !outsz)
    return;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return;
  struct ifreq ifr;
  memset(&ifr, 0, sizeof(ifr));
  snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifn);
  if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
    const struct sockaddr_in *sin = (const struct sockaddr_in *)&ifr.ifr_addr;
    if (inet_ntop(AF_INET, &sin->sin_addr, out, outsz) == NULL)
      out[0] = '\0';
  }
  close(fd);
}

// Detect the interface currently carrying traffic. Prefer the default-route
// interface with the lowest metric (so ethernet wins over wifi when both are
// plugged in), then any other interface that is up. Re-run on every poll so a
// link change (e.g. unplugging ethernet in favor of wifi) is picked up.
static void detect_active_iface(char *out, size_t outsz, int *kind) {
  char best[64] = "";
  long best_metric = -1;

  FILE *f = fopen("/proc/net/route", "r");
  if (f) {
    char line[256];
    if (fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // header; bail out of the loop below
    while (fgets(line, sizeof(line), f)) {
      char ifn[64], dst[16];
      long metric;
      // Columns: Iface Destination Gateway Flags RefCnt Use Metric Mask ...
      // A default route means the interface is the one carrying traffic.
      if (sscanf(line, "%63s %15s %*s %*s %*s %*s %ld", ifn, dst, &metric) ==
              3 &&
          strcmp(dst, "00000000") == 0 &&
          (best_metric < 0 || metric < best_metric)) {
        best_metric = metric;
        snprintf(best, sizeof(best), "%.63s", ifn);
      }
    }
    fclose(f);
  }

  if (!best[0]) {
    DIR *d = opendir("/sys/class/net");
    if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strcmp(e->d_name, "lo") == 0)
          continue;
        if (!iface_operstate_up(e->d_name))
          continue;
        snprintf(best, sizeof(best), "%.63s", e->d_name);
        break;
      }
      closedir(d);
    }
  }

  if (best[0]) {
    snprintf(out, outsz, "%s", best);
    *kind = iface_is_wireless(best) ? NET_KIND_WIFI : NET_KIND_ETHERNET;
  } else {
    out[0] = '\0';
    *kind = NET_KIND_UNKNOWN;
  }
}

// Network: active interface name + link state + optional speed (speed mode)
static void update_network(void) {
  char ifname[64];
  int kind = NET_KIND_UNKNOWN;
  detect_active_iface(ifname, sizeof(ifname), &kind);
  bool up = ifname[0] != '\0';

  // SSID / signal strength are only meaningful for an associated wireless
  // link; both stay empty/-1 otherwise.
  char ssid[64] = "";
  int dbm = 0;
  if (up && kind == NET_KIND_WIFI)
    iface_wifi_info(ifname, ssid, sizeof(ssid), &dbm);

  // Internal IPv4 address of the active interface (empty when unaddressed).
  char ipaddr[64] = "";
  if (up)
    iface_ipaddr(ifname, ipaddr, sizeof(ipaddr));

  // Smooth the instantaneous RSSI so the icon does not flap between adjacent
  // levels; phones average the reading in much the same way.
  static int smooth_dbm;
  static char smooth_if[64];
  bool signal_valid = dbm != 0;
  if (signal_valid) {
    if (strcmp(smooth_if, ifname) != 0)
      smooth_dbm = dbm;
    else
      smooth_dbm += (dbm - smooth_dbm) / 3;
    snprintf(smooth_if, sizeof(smooth_if), "%s", ifname);
  } else {
    smooth_if[0] = '\0';
  }

  Bar *b;
  bool need_speed = false;
  int nai = alt_index("network");
  wl_list_for_each(b, &bar_list, link) {
    if (nai >= 0 && b->alt_on[nai])
      need_speed = true;
    snprintf(b->net_ifname, sizeof(b->net_ifname), "%s", ifname);
    snprintf(b->net_ipaddr, sizeof(b->net_ipaddr), "%s", ipaddr);
    snprintf(b->net_ssid, sizeof(b->net_ssid), "%s", ssid);
    b->net_up = up;
    b->net_kind = kind;
    b->net_signal_valid = signal_valid;
    b->net_dbm = smooth_dbm;
  }
  if (!need_speed || !ifname[0])
    return;

  // Read rx/tx bytes from /proc/net/dev and compute delta speed
  static uint64_t prev_rx, prev_tx;
  static char prev_ifname[64];
  static double last_sec;
  uint64_t rx = 0, tx = 0;
  FILE *f = fopen("/proc/net/dev", "r");
  if (f) {
    char line[512];
    if (fgets(line, sizeof(line), f) == NULL ||
        fgets(line, sizeof(line), f) == NULL)
      line[0] = '\0'; // two header lines
    while (fgets(line, sizeof(line), f)) {
      char ifn[64];
      unsigned long long r, t;
      if (sscanf(line, "%31[^:]: %llu %*u %*u %*u %*u %*u %*u %*u %llu",
                 ifn, &r, &t) == 3 && strcmp(ifn, ifname) == 0) {
        rx = (uint64_t)r;
        tx = (uint64_t)t;
        break;
      }
    }
    fclose(f);
  }

  double now = (double)now_ms() / 1000.0;
  if (prev_ifname[0] && strcmp(prev_ifname, ifname) == 0 && last_sec > 0) {
    double dt = now - last_sec;
    if (dt >= 0.5) {
      double rx_kbps = (double)(rx - prev_rx) / dt / 1024.0;
      double tx_kbps = (double)(tx - prev_tx) / dt / 1024.0;
      wl_list_for_each(b, &bar_list, link) {
        b->net_rx_kbps = rx_kbps;
        b->net_tx_kbps = tx_kbps;
      }
    }
  }
  prev_rx = rx;
  prev_tx = tx;
  snprintf(prev_ifname, sizeof(prev_ifname), "%s", ifname);
  last_sec = now;
}

// PulseAudio sink callback: cache percent and mute state
static void pulse_sink_cb(pa_context *c, const pa_sink_info *i, int eol,
                          void *userdata) {
  if (!i)
    return;
  pa_volume_t avg = pa_cvolume_avg(&i->volume);
  int pct = (int)(((uint64_t)avg * 100 + PA_VOLUME_NORM / 2) /
                  PA_VOLUME_NORM);
  atomic_store(&pa_pct, pct < 0 ? 0 : pct);
  pulse_sink_volume = i->volume;
  pulse_sink_index = i->index;
  pulse_sink_volume_valid =
      pa_cvolume_valid(&pulse_sink_volume) && pulse_sink_volume.channels > 0;
  atomic_store(&pa_muted, i->mute ? 1 : 0);
  int bt = 0;
  const char *api = i->proplist ? pa_proplist_gets(i->proplist, "device.api")
                                : NULL;
  if ((api && strstr(api, "bluez")) ||
      (i->name && strstr(i->name, "bluez")))
    bt = 1;
  atomic_store(&pa_sink_bt, bt);
  atomic_store(&pa_dirty, true);
  IPC_LOG("[pulse] sink pct=%d muted=%d bt=%d\n", atomic_load(&pa_pct),
          atomic_load(&pa_muted), bt);
  if (pulse_event_fd >= 0) {
    uint64_t one = 1;
    ssize_t wr = write(pulse_event_fd, &one, sizeof(one));
    (void)wr;
  }
}

// Source callback: track whether the active input is bluetooth
static void pulse_source_cb(pa_context *c, const pa_source_info *i, int eol,
                            void *userdata) {
  if (!i)
    return;
  int bt = 0;
  const char *api = i->proplist ? pa_proplist_gets(i->proplist, "device.api")
                                : NULL;
  if ((api && strstr(api, "bluez")) ||
      (i->name && strstr(i->name, "bluez")))
    bt = 1;
  atomic_store(&pa_source_bt, bt);
  IPC_LOG("[pulse] source bt=%d\n", bt);
}

static void pulse_query(void) {
  if (!pa_ctx || pa_context_get_state(pa_ctx) != PA_CONTEXT_READY)
    return;
  pa_operation *op =
      pa_context_get_sink_info_by_name(pa_ctx, NULL, pulse_sink_cb, NULL);
  if (op)
    pa_operation_unref(op);
  op = pa_context_get_source_info_by_name(pa_ctx, NULL, pulse_source_cb, NULL);
  if (op)
    pa_operation_unref(op);
}

static void pulse_state_cb(pa_context *c, void *userdata) {
  IPC_LOG("[pulse] state=%d\n", pa_context_get_state(c));
  if (pa_context_get_state(c) == PA_CONTEXT_READY) {
    pa_context_subscribe(c,
                         PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE,
                         NULL, NULL);
    pulse_query();
  }
}

static void pulse_subscribe_cb(pa_context *c,
                               pa_subscription_event_type_t t, uint32_t idx,
                               void *userdata) {
  IPC_LOG("[pulse] event type=%u\n", t);
  if ((t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) == PA_SUBSCRIPTION_EVENT_SINK ||
      (t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) == PA_SUBSCRIPTION_EVENT_SOURCE)
    pulse_query();
}

// Recreate the context so a restarted audio server is picked up.
static void pulse_reconnect(void) {
  if (!pa_ml)
    return;
  atomic_store(&pa_pct, -1);
  atomic_store(&pa_muted, -1);
  atomic_store(&pa_sink_bt, 0);
  atomic_store(&pa_source_bt, 0);
  pulse_sink_volume_valid = false;
  if (pa_ctx) {
    pa_context_disconnect(pa_ctx);
    pa_context_unref(pa_ctx);
  }
  pa_ctx = pa_context_new(pa_mainloop_get_api(pa_ml), "mangobar");
  if (!pa_ctx)
    return;
  pa_context_set_state_callback(pa_ctx, pulse_state_cb, NULL);
  pa_context_set_subscribe_callback(pa_ctx, pulse_subscribe_cb, NULL);
  pa_context_connect(pa_ctx, NULL, PA_CONTEXT_NOFLAGS, NULL);
}

static void pulse_apply_scroll_requests(void) {
  if (!pa_ctx || pa_context_get_state(pa_ctx) != PA_CONTEXT_READY ||
      !pulse_sink_volume_valid)
    return;

  for (;;) {
    PulseScrollRequest req;
    pthread_mutex_lock(&pulse_scroll_mutex);
    if (pulse_scroll_head == pulse_scroll_tail) {
      pthread_mutex_unlock(&pulse_scroll_mutex);
      break;
    }
    req = pulse_scroll_queue[pulse_scroll_head];
    pulse_scroll_head = (pulse_scroll_head + 1) % PULSE_SCROLL_QUEUE_MAX;
    pthread_mutex_unlock(&pulse_scroll_mutex);

    if (req.step <= 0.0 || !isfinite(req.step) || !isfinite(req.max_pct))
      continue;

    double ui_max_pct =
        (double)PA_VOLUME_UI_MAX * 100.0 / (double)PA_VOLUME_NORM;
    double max_pct = req.max_pct < 0.0 ? 0.0 : req.max_pct;
    if (max_pct > ui_max_pct)
      max_pct = ui_max_pct;
    if (req.step > ui_max_pct)
      req.step = ui_max_pct;

    pa_volume_t max_volume =
        (pa_volume_t)llround(max_pct * PA_VOLUME_NORM / 100.0);
    int64_t delta =
        llround(req.step * (double)PA_VOLUME_NORM / 100.0);
    if (delta < 1)
      delta = 1;

    pa_cvolume next = pulse_sink_volume;
    for (uint8_t ch = 0; ch < next.channels; ch++) {
      int64_t value = next.values[ch];
      if (req.direction > 0) {
        value += delta;
        if (value > max_volume)
          value = max_volume;
      } else {
        value -= delta;
      }
      if (value < 0)
        value = 0;
      next.values[ch] = (pa_volume_t)value;
    }
    pulse_sink_volume = next;
    pa_operation *op = pa_context_set_sink_volume_by_index(
        pa_ctx, pulse_sink_index, &next, NULL, NULL);
    if (op)
      pa_operation_unref(op);
  }
}

static void *pulse_thread_fn(void *arg) {
  uint64_t last_try = 0;
  while (atomic_load(&pa_running) && pa_ml) {
    pulse_apply_scroll_requests();
    // 100 ms bound keeps the reconnect check live without busy polling.
    if (pa_mainloop_prepare(pa_ml, 100000) < 0)
      break;
    if (pa_mainloop_poll(pa_ml) < 0)
      break;
    if (pa_mainloop_dispatch(pa_ml) < 0)
      break;
    if (pa_ctx && (pa_context_get_state(pa_ctx) == PA_CONTEXT_FAILED ||
                   pa_context_get_state(pa_ctx) == PA_CONTEXT_TERMINATED)) {
      uint64_t now = now_ms();
      if (now - last_try >= 2000) {
        last_try = now;
        IPC_LOG("[pulse] reconnecting\n");
        pulse_reconnect();
      }
    }
  }
  return NULL;
}

static void adjust_volume_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile || !pa_ml)
    return;
  g_cfg_ptr = &bar->profile->config;
  PulseScrollRequest req = {
      .direction = direction,
      .step = g_cfg.volume_scroll_step,
      .max_pct = g_cfg.volume_max,
  };
  if (req.step <= 0.0 || !isfinite(req.step) || !isfinite(req.max_pct))
    return;

  pthread_mutex_lock(&pulse_scroll_mutex);
  int next = (pulse_scroll_tail + 1) % PULSE_SCROLL_QUEUE_MAX;
  if (next != pulse_scroll_head) {
    pulse_scroll_queue[pulse_scroll_tail] = req;
    pulse_scroll_tail = next;
  }
  pthread_mutex_unlock(&pulse_scroll_mutex);
  pa_mainloop_wakeup(pa_ml);
}

// Create the persistent PulseAudio context (called once).
static void pulse_init(void) {
  if (pa_ml)
    return;
  pa_ml = pa_mainloop_new();
  if (!pa_ml)
    return;
  pulse_event_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  pa_mainloop_api *api = pa_mainloop_get_api(pa_ml);
  pa_ctx = pa_context_new(api, "mangobar");
  if (!pa_ctx) {
    if (pulse_event_fd >= 0)
      close(pulse_event_fd);
    pulse_event_fd = -1;
    pa_mainloop_free(pa_ml);
    pa_ml = NULL;
    return;
  }
  pa_context_set_state_callback(pa_ctx, pulse_state_cb, NULL);
  pa_context_set_subscribe_callback(pa_ctx, pulse_subscribe_cb, NULL);
  pa_context_connect(pa_ctx, NULL, PA_CONTEXT_NOFLAGS, NULL);
  atomic_store(&pa_running, true);
  pthread_create(&pulse_thread, NULL, pulse_thread_fn, NULL);
}

static void update_volume() {
  int pct = atomic_load(&pa_pct);
  int muted = atomic_load(&pa_muted);
  Bar *bar;
  wl_list_for_each(bar, &bar_list, link) {
    // PulseAudio not ready yet: keep 0% until the first sink event arrives.
    bar->volume_pct = pct >= 0 ? pct : 0;
    bar->volume_muted = muted == 1;
    bar->volume_bt = atomic_load(&pa_sink_bt) || atomic_load(&pa_source_bt);
  }
}

static bool set_backlight_value(const char *device, unsigned int value) {
  char path[256], text[16];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           device);
  if (access(path, W_OK) == 0) {
    FILE *f = fopen(path, "w");
    if (f) {
      int len = snprintf(text, sizeof(text), "%u", value);
      bool written =
          len > 0 && fwrite(text, 1, (size_t)len, f) == (size_t)len;
      if (fclose(f) != 0)
        written = false;
      if (written)
        return true;
    }
  }

  // Match brightnessctl's fallback for backlights that are not writable by
  // the user session.
  sd_bus *bus = NULL;
  int ret = sd_bus_default_system(&bus);
  if (ret >= 0) {
    ret = sd_bus_call_method(
        bus, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
        "org.freedesktop.login1.Session", "SetBrightness", NULL, NULL, "ssu",
        "backlight", device, value);
    sd_bus_unref(bus);
  }
  IPC_LOG("[brightness] logind set device=%s value=%u ret=%d\n", device,
          value, ret);
  return ret >= 0;
}

static void adjust_brightness_scroll(Bar *bar, int direction) {
  if (!bar || !bar->profile)
    return;
  g_cfg_ptr = &bar->profile->config;
  ProfileRuntime *rt = bar->rt;
  if (!rt)
    return;
  if (!rt->brightness_dev_init)
    update_brightness();
  if (!rt->brightness_dev[0])
    return;

  double step = g_cfg.brightness_scroll_step;
  if (step <= 0.0 || !isfinite(step))
    return;

  char path[256], max_path[256];
  snprintf(path, sizeof(path), "/sys/class/backlight/%.63s/brightness",
           rt->brightness_dev);
  snprintf(max_path, sizeof(max_path),
           "/sys/class/backlight/%.63s/max_brightness", rt->brightness_dev);
  unsigned int current = 0, maximum = 0;
  FILE *f = fopen(path, "r");
  if (f) {
    if (fscanf(f, "%u", &current) != 1)
      current = 0;
    fclose(f);
  }
  f = fopen(max_path, "r");
  if (f) {
    if (fscanf(f, "%u", &maximum) != 1)
      maximum = 0;
    fclose(f);
  }
  if (maximum == 0)
    return;

  long delta = lround(step * (double)maximum / 100.0);
  if (delta < 1)
    delta = 1;
  long target = (long)current + (direction > 0 ? delta : -delta);
  if (target < 0)
    target = 0;
  if (target > (long)maximum)
    target = maximum;
  if (set_backlight_value(rt->brightness_dev, (unsigned int)target))
    brightness_dirty = true;
}

// Battery: scan /sys/class/power_supply and fill per-instance state so
// "battery" (first battery found) and "battery#BAT0"/"battery#BAT1" can be
// shown separately. Re-scanning every update also picks up batteries that are
// hot-plugged or removed.
static void update_battery(void) {
  char devs[MANGOBAR_MAX_BATTERIES][32];
  int caps[MANGOBAR_MAX_BATTERIES];
  char status[MANGOBAR_MAX_BATTERIES][16];
  bool have[MANGOBAR_MAX_BATTERIES] = {false};
  int n = 0;
  bool any_charging = false;

  DIR *d = opendir("/sys/class/power_supply");
  if (d) {
    struct dirent *e;
    while ((e = readdir(d)) && n < MANGOBAR_MAX_BATTERIES) {
      char p[320], type[32] = {0};
      snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
      FILE *f = fopen(p, "r");
      if (!f || !fgets(type, sizeof(type), f) ||
          strncmp(type, "Battery", 7) != 0) {
        if (f)
          fclose(f);
        continue;
      }
      fclose(f);

      char st[32] = {0};
      snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", e->d_name);
      f = fopen(p, "r");
      if (f) {
        if (fgets(st, sizeof(st), f)) {
          st[strcspn(st, "\n")] = '\0';
          if (strncmp(st, "Charging", 8) == 0)
            any_charging = true;
        }
        fclose(f);
      }

      int cap = -1;
      snprintf(p, sizeof(p), "/sys/class/power_supply/%s/capacity", e->d_name);
      f = fopen(p, "r");
      if (f) {
        if (fscanf(f, "%d", &cap) != 1)
          cap = -1;
        fclose(f);
      }

      // Keep devices sorted so the default "battery" is always the first one
      // (e.g. BAT0) regardless of readdir order.
      int ins = n;
      while (ins > 0 && strcmp(e->d_name, devs[ins - 1]) < 0) {
        snprintf(devs[ins], sizeof(devs[ins]), "%s", devs[ins - 1]);
        caps[ins] = caps[ins - 1];
        snprintf(status[ins], sizeof(status[ins]), "%s", status[ins - 1]);
        have[ins] = have[ins - 1];
        ins--;
      }
      snprintf(devs[ins], sizeof(devs[ins]), "%.31s", e->d_name);
      caps[ins] = cap;
      snprintf(status[ins], sizeof(status[ins]), "%s",
               st[0] ? st : "Unknown");
      have[ins] = cap >= 0;
      n++;
    }
    closedir(d);
  }

  bool on_ac = any_charging;
  d = opendir("/sys/class/power_supply");
  if (d) {
    struct dirent *e;
    while ((e = readdir(d))) {
      char p[320], type[32] = {0};
      snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
      FILE *f = fopen(p, "r");
      if (f && fgets(type, sizeof(type), f) &&
          strncmp(type, "Mains", 5) == 0) {
        fclose(f);
        snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);
        f = fopen(p, "r");
        if (f) {
          int on = 0;
          if (fscanf(f, "%d", &on) == 1 && on)
            on_ac = true;
          fclose(f);
        }
      } else if (f) {
        fclose(f);
      }
    }
    closedir(d);
  }

  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    if (!b->profile)
      continue;
    const MangoConfig *cfg = &b->profile->config;
    for (int i = 0; i < cfg->battery_count; i++) {
      const MangoBatteryCfg *bc = &cfg->batteries[i];
      int idx = -1;
      if (bc->device[0]) {
        for (int j = 0; j < n; j++)
          if (strcmp(devs[j], bc->device) == 0) {
            idx = j;
            break;
          }
      } else if (n > 0) {
        idx = 0; // default: first battery
      }
      if (idx >= 0 && have[idx]) {
        int pct = caps[idx];
        if (pct < 0)
          pct = 0;
        if (pct > 100)
          pct = 100;
        b->battery_pct[i] = pct;
        b->battery_present[i] = true;
        snprintf(b->battery_status[i], sizeof(b->battery_status[i]), "%s",
                 status[idx]);
      } else {
        b->battery_pct[i] = 0;
        b->battery_present[i] = false;
        snprintf(b->battery_status[i], sizeof(b->battery_status[i]), "%s",
                 "Unknown");
      }
      b->battery_on_ac[i] = on_ac;
    }
  }
}

// CPU load/usage. The percentage is a rate, so sampling windows shorter than
// 500ms are skipped to avoid noisy spikes from scroll-triggered refreshes.
static void update_cpu(void) {
  uint64_t ms = now_ms();
  if (ms - last_cpu_ms < 500)
    return;
  last_cpu_ms = ms;
  FILE *f = fopen("/proc/stat", "r");
  if (f) {
    char cpu[8];
    int user, nice, system, idle;
    if (fscanf(f, "%s %d %d %d %d", cpu, &user, &nice, &system, &idle) == 5) {
      int total = user + nice + system + idle;
      int pct = 0;
      if (cpu_prev_total) {
        int total_d = total - cpu_prev_total;
        int idle_d = idle - cpu_prev_idle;
        if (total_d)
          pct = 100 * (total_d - idle_d) / total_d;
      }
      cpu_prev_total = total;
      cpu_prev_idle = idle;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_pct = pct;
    }
    fclose(f);
  }
  FILE *lf = fopen("/proc/loadavg", "r");
  if (lf) {
    double load1 = 0;
    if (fscanf(lf, "%lf", &load1) == 1) {
      // Round up to two decimals, matching loadavg's usual display.
      load1 = ceil(load1 * 100.0) / 100.0;
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->cpu_load = load1;
    }
    fclose(lf);
  }
}

static void update_mem(void) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (f) {
    unsigned long long total = 0, avail = 0;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
      if (strncmp(line, "MemTotal:", 9) == 0)
        sscanf(line + 9, "%llu", &total);
      else if (strncmp(line, "MemAvailable:", 13) == 0)
        sscanf(line + 13, "%llu", &avail);
    }
    fclose(f);
    if (avail > total)
      avail = total;
    unsigned long long used = total - avail;
    int pct = total ? 100 - (int)(avail * 100ULL / total) : 0;
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      b->mem_pct = pct;
      b->mem_used_bytes = used * 1024ULL;
      b->mem_total_bytes = total * 1024ULL;
      b->mem_avail_bytes = avail * 1024ULL;
    }
  }
}

// sysfs exposes temperatures in millidegrees Celsius.
static bool read_temperature_file(const char *path, int *milli_celsius) {
  FILE *f = fopen(path, "r");
  if (!f)
    return false;
  char buf[64];
  bool ok = fgets(buf, sizeof(buf), f) != NULL;
  fclose(f);
  if (!ok)
    return false;
  char *end = NULL;
  errno = 0;
  long value = strtol(buf, &end, 10);
  if (errno || end == buf)
    return false;
  while (*end && isspace((unsigned char)*end))
    end++;
  if (*end || value < -273150 || value > 1000000)
    return false;
  *milli_celsius = (int)value;
  return true;
}

static void read_sysfs_name(const char *path, char *name, size_t namesz) {
  name[0] = '\0';
  FILE *f = fopen(path, "r");
  if (!f)
    return;
  if (fgets(name, (int)namesz, f)) {
    size_t n = strlen(name);
    while (n > 0 && isspace((unsigned char)name[n - 1]))
      name[--n] = '\0';
  } else {
    name[0] = '\0';
  }
  fclose(f);
}

static bool find_hwmon_by_name(const char *needle, bool substring,
                               const char *input, char *used_path,
                               size_t used_sz, int *milli_celsius) {
  if (!needle || !*needle || !input || !*input)
    return false;
  DIR *dir = opendir("/sys/class/hwmon");
  if (!dir)
    return false;
  bool found = false;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (entry->d_name[0] == '.')
      continue;
    char name_path[512], name[128];
    snprintf(name_path, sizeof(name_path), "/sys/class/hwmon/%s/name",
             entry->d_name);
    read_sysfs_name(name_path, name, sizeof(name));
    bool match = substring ? strstr(name, needle) != NULL
                           : strcmp(name, needle) == 0;
    if (!match)
      continue;
    char path[512];
    snprintf(path, sizeof(path), "/sys/class/hwmon/%s/%s", entry->d_name,
             input);
    if (!read_temperature_file(path, milli_celsius))
      continue;
    snprintf(used_path, used_sz, "%s", path);
    found = true;
    break;
  }
  closedir(dir);
  return found;
}

static bool find_hwmon_in_abs(const char *parent, const char *input,
                              char *used_path, size_t used_sz,
                              int *milli_celsius) {
  if (!parent || !*parent || !input || !*input)
    return false;
  DIR *dir = opendir(parent);
  if (!dir)
    return false;
  bool found = false;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (strncmp(entry->d_name, "hwmon", 5) != 0)
      continue;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s/%s", parent, entry->d_name, input);
    if (!read_temperature_file(path, milli_celsius))
      continue;
    snprintf(used_path, used_sz, "%s", path);
    found = true;
    break;
  }
  closedir(dir);
  return found;
}

static bool resolve_temperature(const MangoTemperatureCfg *tc,
                                char *used_path, size_t used_sz,
                                int *milli_celsius) {
  const char *input =
      tc->input_filename[0] ? tc->input_filename : "temp1_input";

  // Explicit selectors are honored strictly: if the requested device is not
  // available, do not silently show an unrelated sensor.
  if (tc->hwmon_by_name[0])
    return find_hwmon_by_name(tc->hwmon_by_name, true, input, used_path,
                              used_sz, milli_celsius);
  if (tc->hwmon_path_count > 0) {
    for (int i = 0; i < tc->hwmon_path_count; i++)
      if (read_temperature_file(tc->hwmon_paths[i], milli_celsius)) {
        snprintf(used_path, used_sz, "%s", tc->hwmon_paths[i]);
        return true;
      }
    return false;
  }
  if (tc->hwmon_path_abs[0])
    return find_hwmon_in_abs(tc->hwmon_path_abs, input, used_path, used_sz,
                             milli_celsius);
  if (tc->hwmon_name[0])
    return find_hwmon_by_name(tc->hwmon_name, false, input, used_path, used_sz,
                              milli_celsius);
  // Default to thermal_zone0 when no explicit selector is set.
  int zone = tc->thermal_zone >= 0 ? tc->thermal_zone : 0;
  char path[512];
  snprintf(path, sizeof(path), "/sys/class/thermal/thermal_zone%d/temp", zone);
  if (!read_temperature_file(path, milli_celsius))
    return false;
  snprintf(used_path, used_sz, "%s", path);
  return true;
}

static bool profile_has_active_bar(const MangoConfigProfile *profile);

static bool config_uses_module(const MangoConfig *cfg, int module) {
  for (int i = 0; i < cfg->left_count; i++)
    if (cfg->left_order[i] == module)
      return true;
  for (int i = 0; i < cfg->center_count; i++)
    if (cfg->center_order[i] == module)
      return true;
  for (int i = 0; i < cfg->right_count; i++)
    if (cfg->right_order[i] == module)
      return true;
  return false;
}

// Returns true when the visible temperature state changed. Readings are
// resolved once and cached per profile, so multiple outputs do not repeat
// discovery and polling only opens the cached input path.
static bool update_temperature(void) {
  bool changed = false;

  for (size_t i = 0; i < g_config_set.count; i++) {
    MangoConfigProfile *profile = &g_config_set.profiles[i];
    ProfileRuntime *rt = &g_runtimes[i];
    if (!profile_has_active_bar(profile) ||
        !config_uses_module(&profile->config, M_TEMPERATURE))
      continue;

    const MangoTemperatureCfg *tc = &profile->config.temperature;
    bool was_present = rt->temperature_present;
    int was_celsius = rt->temperature_c;
    int was_milli = rt->temperature_milli;
    int milli = 0;
    bool ok = false;

    if (!rt->temperature_resolved) {
      ok = resolve_temperature(tc, rt->temperature_path,
                               sizeof(rt->temperature_path), &milli);
      rt->temperature_resolved = true;
    } else if (rt->temperature_path[0]) {
      ok = read_temperature_file(rt->temperature_path, &milli);
    }

    if (!ok) {
      rt->temperature_present = false;
    } else {
      rt->temperature_milli = milli;
      rt->temperature_c = (int)lround(milli / 1000.0);
      rt->temperature_present = true;
    }
    if (rt->temperature_present != was_present ||
        (rt->temperature_present &&
         (rt->temperature_c != was_celsius ||
          temperature_fahrenheit(rt->temperature_milli) !=
              temperature_fahrenheit(was_milli) ||
          temperature_kelvin(rt->temperature_milli) !=
              temperature_kelvin(was_milli))))
      changed = true;
  }
  return changed;
}

static void update_clock(void) {
  time_t now = time(NULL);
  struct tm *tm = localtime(&now);
  char ts[16];
  strftime(ts, sizeof(ts), "%H:%M", tm);
  Bar *b;
  wl_list_for_each(b, &bar_list, link) strcpy(b->time_str, ts);
}

// Full refresh of every polled system module (startup and forced refreshes).
static void update_system_info(void) {
  update_cpu();
  update_mem();
  update_temperature();
  update_brightness();
  update_volume();
  update_battery();
  update_network();
  update_clock();
}

// Effective polling interval (seconds) for a polled module: a positive
// per-module override wins, otherwise the global "sys-interval" applies.
// Always returns at least 1 so callers can compare directly against it.
static int effective_interval(int override_sec) {
  int base = g_config_set.profiles[0].config.sys_interval;
  if (base <= 0)
    base = 1;
  return override_sec > 0 ? override_sec : base;
}

// Run a custom module command and store its (trimmed) output.
static bool run_custom_module(MangoCustomModule *cm) {
  if (!cm->enabled || !cm->exec[0])
    return false;
  FILE *fp = popen(cm->exec, "r");
  if (!fp) {
    cm->last_run_ms = now_ms();
    return false;
  }
  size_t n = fread(cm->output, 1, sizeof(cm->output) - 1, fp);
  pclose(fp);
  while (n > 0 && (cm->output[n - 1] == '\n' || cm->output[n - 1] == '\r' ||
                   cm->output[n - 1] == ' ' || cm->output[n - 1] == '\t'))
    n--;
  cm->output[n] = '\0';
  cm->last_run_ms = now_ms();
  return true;
}

// Whether any active bar currently uses this profile.
static bool profile_has_active_bar(const MangoConfigProfile *profile) {
  Bar *b;
  wl_list_for_each(b, &bar_list, link)
    if (b->active && b->profile == profile)
      return true;
  return false;
}

// Force a profile's custom modules to run on the next refresh.
static void profile_custom_force_refresh(MangoConfigProfile *profile) {
  MangoConfig *cfg = &profile->config;
  for (int i = 0; i < cfg->custom_count; i++)
    cfg->customs[i].last_run_ms = 0;
}

// Refresh due custom modules; returns true when any output changed.
static bool update_custom_modules(void) {
  bool changed = false;
  uint64_t now = now_ms();
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfigProfile *profile = &g_config_set.profiles[pi];
    if (!profile_has_active_bar(profile))
      continue;
    MangoConfig *cfg = &profile->config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || !cm->exec[0])
        continue;
      bool sig_dirty = custom_signal_dirty[pi][i];
      custom_signal_dirty[pi][i] = 0;
      uint64_t due = (uint64_t)(cm->interval > 0 ? cm->interval : 0) * 1000u;
      if (sig_dirty || cm->last_run_ms == 0 ||
          (due > 0 && now - cm->last_run_ms >= due)) {
        if (run_custom_module(cm))
          changed = true;
      }
    }
  }
  return changed;
}

static void tray_set_dirty() {
  Bar *b;
  wl_list_for_each(b, &bar_list, link) {
    b->redraw = true;
    b->tray_hotspot_count = 0;
  }
}

static void custom_signal_handler(int signo) {
  for (int i = 0; i < custom_signal_count; i++) {
    if (custom_signal_map[i].signo == signo)
      custom_signal_dirty[custom_signal_map[i].pi][custom_signal_map[i].ci] = 1;
  }
  if (signal_fd >= 0) {
    uint64_t one = 1;
    ssize_t r = write(signal_fd, &one, sizeof(one));
    (void)r;
  }
}

// Install SIGRTMIN+N handlers for custom modules that declare a "signal".
static void register_custom_signals(void) {
  signal_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (signal_fd < 0)
    return;
  for (size_t pi = 0; pi < g_config_set.count; pi++) {
    MangoConfig *cfg = &g_config_set.profiles[pi].config;
    for (int i = 0; i < cfg->custom_count; i++) {
      MangoCustomModule *cm = &cfg->customs[i];
      if (!cm->enabled || cm->signal <= 0)
        continue;
      int signo = SIGRTMIN + cm->signal;
      if (signo > SIGRTMAX) {
        IPC_LOG("[signal] config[%zu] custom-%s: signal %d out of range (max %d)\n",
                pi, cm->name, cm->signal, SIGRTMAX - SIGRTMIN);
        continue;
      }
      if (custom_signal_count <
          MANGOBAR_MAX_CONFIGS * MANGOBAR_MAX_CUSTOM) {
        custom_signal_map[custom_signal_count].signo = signo;
        custom_signal_map[custom_signal_count].pi = (int)pi;
        custom_signal_map[custom_signal_count].ci = i;
        custom_signal_count++;
      }
      struct sigaction sa;
      memset(&sa, 0, sizeof(sa));
      sa.sa_handler = custom_signal_handler;
      sigemptyset(&sa.sa_mask);
      sa.sa_flags = SA_RESTART;
      sigaction(signo, &sa, NULL);
      IPC_LOG("[signal] config[%zu] custom-%s registered on SIGRTMIN+%d (%d)\n",
              pi, cm->name, cm->signal, signo);
    }
  }
}

static void event_loop() {
  int wl_fd = wl_display_get_fd(display);
  while (running) {
    int tray_fd = tray ? tray_get_fd(tray) : -1;
    struct pollfd fds[6];
    int nfds = 0, ipc_idx = -1, tray_idx = -1, pa_idx = -1, udev_idx = -1;
    int signal_idx = -1;
    fds[nfds++] =
        (struct pollfd){.fd = wl_fd, .events = POLLIN | POLLERR | POLLHUP};
    if (signal_fd >= 0) {
      signal_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = signal_fd, .events = POLLIN};
    }
    if (ipc_fd >= 0) {
      ipc_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = ipc_fd, .events = POLLIN};
    }
    if (tray_fd >= 0) {
      tray_idx = nfds;
      short tev = tray_get_events(tray);
      fds[nfds++] = (struct pollfd){.fd = tray_fd,
                                    .events = (short)(POLLIN | tev)};
    }
    if (pulse_event_fd >= 0) {
      pa_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = pulse_event_fd, .events = POLLIN};
    }
    if (g_udev_fd >= 0) {
      udev_idx = nfds;
      fds[nfds++] = (struct pollfd){.fd = g_udev_fd, .events = POLLIN};
    }
    // Short timeout while refreshing or the menu is open.
    int timeout = 1000;
    if (sys_refresh)
      timeout = 100;
    else if (popup.open)
      timeout = 50;
    {
      Bar *wb;
      wl_list_for_each(wb, &bar_list, link) if (wb->commit_pending) {
        if (timeout > 15)
          timeout = 15;
        break;
      }
    }

    // Canonical libwayland read pattern: prepare, poll, read, dispatch.
    // Exit only when the compositor socket is gone (POLLHUP/POLLERR or a
    // failed read), not when a layer surface is closed (e.g. TTY switch).
    int prep = wl_display_prepare_read(display);
    if (prep != 0) {
      if (wl_display_dispatch_pending(display) < 0) {
        IPC_LOG("[wl] dispatch failed, exiting\n");
        break;
      }
    } else {
      if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] flush failed errno=%d, exiting\n", errno);
        break;
      }
      int ret = poll(fds, (nfds_t)nfds, timeout);
      if (ret < 0) {
        if (errno == EINTR) {
          wl_display_cancel_read(display);
          continue;
        }
        break;
      }
      if (fds[0].revents & (POLLERR | POLLHUP)) {
        wl_display_cancel_read(display);
        IPC_LOG("[wl] compositor exited, exiting\n");
        break;
      }
      if (fds[0].revents & POLLIN) {
        if (wl_display_read_events(display) < 0) {
          IPC_LOG("[wl] read failed, exiting\n");
          break;
        }
        if (wl_display_dispatch_pending(display) < 0) {
          IPC_LOG("[wl] dispatch failed, exiting\n");
          break;
        }
      } else {
        wl_display_cancel_read(display);
      }
    }
    if (signal_idx >= 0 && (fds[signal_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(signal_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (ipc_idx >= 0 && (fds[ipc_idx].revents & POLLIN)) {
      ssize_t n = read(ipc_fd, ipc_buf + ipc_buf_len,
                       sizeof(ipc_buf) - ipc_buf_len - 1);
      if (n > 0) {
        ipc_buf_len += n;
        ipc_buf[ipc_buf_len] = '\0';
        IPC_LOG("[ipc] read n=%zd buflen=%zu\n", n, ipc_buf_len);
        process_ipc_data();
      } else if (n == 0 || (n < 0 && errno != EAGAIN)) {
        IPC_LOG("[ipc] read EOF/ERR n=%zd errno=%d, closing fd\n", n, errno);
        close(ipc_fd);
        ipc_fd = -1;
        ipc_buf_len = 0;
      }
    }
    if (tray_idx >= 0 && (fds[tray_idx].revents & (POLLIN | POLLOUT))) {
      tray_dispatch(tray);
    }
    if (pa_idx >= 0 && (fds[pa_idx].revents & POLLIN)) {
      uint64_t v;
      while (read(pulse_event_fd, &v, sizeof(v)) > 0)
        ;
    }
    if (udev_idx >= 0 && (fds[udev_idx].revents & POLLIN))
      udev_dispatch();
    if (sys_refresh) {
      sys_refresh = false;
      update_system_info();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (atomic_exchange(&pa_dirty, false)) {
      update_volume();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (brightness_dirty) {
      brightness_dirty = false;
      update_brightness();
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    if (update_custom_modules()) {
      Bar *b;
      wl_list_for_each(b, &bar_list, link) b->redraw = true;
    }
    static time_t last_sec;
    static time_t last_cpu_sec, last_mem_sec, last_temp_sec, last_net_sec;
    static time_t last_tray_refresh;
    time_t sec = time(NULL);
    // Auto-reconnect the watch connection if it drops
    static time_t last_reconnect;
    if (ipc_fd < 0 && sec - last_reconnect >= 2) {
      last_reconnect = sec;
      IPC_LOG("[ipc] reconnecting...\n");
      ipc_connect();
      if (ipc_fd >= 0)
        ipc_subscribe();
    }
    {
      const MangoConfig *poll_cfg = &g_config_set.profiles[0].config;
      bool sys_changed = false;
      // Event-driven fallbacks (backlight, volume), the clock and battery keep
      // refreshing on the global sys-interval.
      if (sec - last_sec >= effective_interval(0)) {
        last_sec = sec;
        update_brightness();
        update_volume();
        update_battery();
        update_clock();
        sys_changed = true;
      }
      // Polled modules honor their own interval when configured.
      if (sec - last_cpu_sec >= effective_interval(poll_cfg->cpu_interval)) {
        last_cpu_sec = sec;
        update_cpu();
        sys_changed = true;
      }
      if (sec - last_mem_sec >= effective_interval(poll_cfg->mem_interval)) {
        last_mem_sec = sec;
        update_mem();
        sys_changed = true;
      }
      if (sec - last_temp_sec >=
          effective_interval(poll_cfg->temperature.interval)) {
        last_temp_sec = sec;
        if (update_temperature())
          sys_changed = true;
      }
      if (sec - last_net_sec >= effective_interval(poll_cfg->net_interval)) {
        last_net_sec = sec;
        update_network();
        sys_changed = true;
      }
      if (sys_changed) {
        Bar *b;
        wl_list_for_each(b, &bar_list, link) b->redraw = true;
      }
    }
    // Periodically refresh the tray to rediscover items
    if (tray && sec - last_tray_refresh >= 10) {
      last_tray_refresh = sec;
      tray_refresh(tray);
    }
    // Auto-open submenus on hover
    menu_hover_tick();
    // Retry opening the tray menu when its property wasn't ready
    if (popup.pending_id[0] && now_ms() - popup.pending_ms >= 300) {
      MangobarTrayItem *pi = find_tray_item(popup.pending_id);
      Bar *pb = popup.pending_bar;
      int px = popup.pending_x, py = popup.pending_y;
      uint32_t pserial = popup.pending_serial;
      popup.pending_id[0] = '\0';
      popup.pending_bar = NULL;
      if (pi && pb && tray_item_has_menu(pi))
        menu_open(pb, pi, px, py, pserial);
    }
    static time_t last_tick;
    if (sec - last_tick >= 5) {
      last_tick = sec;
      Bar *bt;
      wl_list_for_each(bt, &bar_list, link)
          IPC_LOG("[tick] %s ipc_fd=%d redraw=%d\n", bt->name, ipc_fd,
                  bt->redraw);
    }
    Bar *b;
    wl_list_for_each(b, &bar_list, link) {
      if (b->redraw && b->configured) {
        b->redraw = false;
        draw_bar(b);
      }
    }
  }
}

// ---------- Style initialization ----------
static void apply_css_resolved(ModuleStyle *ms, Style s) {
  if (s.color_set)
    hex_to_pixman(s.color, &ms->fg);
  if (s.background_set) {
    hex_to_pixman(s.background, &ms->bg);
    ms->bg_gradient = s.bg_gradient;
    ms->gradient_dir = s.gradient_dir;
    hex_to_pixman(s.gradient_end, &ms->gradient_end);
  }
  if (s.padding_left_set)
    ms->pad_l = s.padding_left;
  if (s.padding_right_set)
    ms->pad_r = s.padding_right;
  if (s.margin_left_set)
    ms->margin_l = s.margin_left;
  if (s.margin_right_set)
    ms->margin_r = s.margin_right;
  if (s.radius_set)
    ms->radius = s.radius;
  if (s.min_width_set)
    ms->min_width = s.min_width;
}

static void apply_css(ModuleStyle *ms, const char *module, const char *state) {
  apply_css_resolved(ms, style_resolve(&g_style_sheet, module, state));
}

static void init_profile_styles(ProfileRuntime *rt, MangoConfigProfile *profile) {
  rt->profile = profile;
  ModuleStyle *all[] = {&rt->st_tags[0], &rt->st_tags[1], &rt->st_tags[2],
                        &rt->st_tags[3], &rt->st_tags[4], &rt->st_layout,
                        &rt->st_title,   &rt->st_clock,   &rt->st_clock_date, &rt->st_cpu,
                        &rt->st_mem,     &rt->st_temperature,
                        &rt->st_temperature_warning,
                        &rt->st_temperature_critical, &rt->st_brightness, &rt->st_volume,
                        &rt->st_keymode, &rt->st_keyboardlayout, &rt->st_network,
                        &rt->st_hide_clients, &rt->st_battery, &rt->st_overview,
                        &rt->st_separator, &rt->st_tray, &rt->st_bar, &rt->st_bar_sel};
  for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
    all[i]->radius = profile->config.radius_default;
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].radius = profile->config.radius_default;
  }
  // Tags/layout default to pill shape; CSS border-radius overrides this.
  for (int i = 0; i < 5; i++)
    rt->st_tags[i].radius = -1;
  rt->st_layout.radius = -1;
  for (int i = 0; i < 5; i++)
    rt->st_tags[i].center = true;
  rt->st_layout.center = true;
  rt->st_overview.center = true;

  hex_to_pixman(active_fg_color_hex, &rt->st_tags[0].fg);
  hex_to_pixman(active_bg_color_hex, &rt->st_tags[0].bg);
  hex_to_pixman(occupied_fg_color_hex, &rt->st_tags[1].fg);
  hex_to_pixman(occupied_bg_color_hex, &rt->st_tags[1].bg);
  hex_to_pixman(urgent_fg_color_hex, &rt->st_tags[2].fg);
  hex_to_pixman(urgent_bg_color_hex, &rt->st_tags[2].bg);
  hex_to_pixman(empty_fg_color_hex, &rt->st_tags[3].fg);
  hex_to_pixman(empty_bg_color_hex, &rt->st_tags[3].bg);
  hex_to_pixman(inactive_fg_color_hex, &rt->st_tags[4].fg);
  hex_to_pixman(inactive_bg_color_hex, &rt->st_tags[4].bg);

  hex_to_pixman(layout_fg_color_hex, &rt->st_layout.fg);
  hex_to_pixman(layout_bg_color_hex, &rt->st_layout.bg);
  hex_to_pixman(title_fg_color_hex, &rt->st_title.fg);
  hex_to_pixman(title_bg_color_hex, &rt->st_title.bg);

  hex_to_pixman(cpu_fg_color_hex, &rt->st_cpu.fg);
  hex_to_pixman(cpu_bg_color_hex, &rt->st_cpu.bg);
  hex_to_pixman(mem_fg_color_hex, &rt->st_mem.fg);
  hex_to_pixman(mem_bg_color_hex, &rt->st_mem.bg);
  hex_to_pixman(temperature_fg_color_hex, &rt->st_temperature.fg);
  hex_to_pixman(temperature_bg_color_hex, &rt->st_temperature.bg);
  rt->st_temperature_warning = rt->st_temperature;
  rt->st_temperature_critical = rt->st_temperature;
  hex_to_pixman(temperature_alert_bg_color_hex,
                &rt->st_temperature_warning.bg);
  hex_to_pixman(temperature_alert_bg_color_hex,
                &rt->st_temperature_critical.bg);
  hex_to_pixman(brightness_fg_color_hex, &rt->st_brightness.fg);
  hex_to_pixman(brightness_bg_color_hex, &rt->st_brightness.bg);
  hex_to_pixman(volume_fg_color_hex, &rt->st_volume.fg);
  hex_to_pixman(volume_bg_color_hex, &rt->st_volume.bg);
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock.bg);
  for (int i = 0; i < MANGOBAR_MAX_CUSTOM; i++) {
    rt->st_custom[i].fg = rt->st_clock.fg;
    rt->st_custom[i].bg = rt->st_clock.bg;
  }
  hex_to_pixman(clock_fg_color_hex, &rt->st_clock_date.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_clock_date.bg);
  hex_to_pixman(keymode_fg_color_hex, &rt->st_keymode.fg);
  hex_to_pixman(keymode_bg_color_hex, &rt->st_keymode.bg);
  hex_to_pixman(keyboardlayout_fg_color_hex, &rt->st_keyboardlayout.fg);
  hex_to_pixman(keyboardlayout_bg_color_hex, &rt->st_keyboardlayout.bg);
  hex_to_pixman(clock_fg_color_hex, &rt->st_network.fg);
  hex_to_pixman(clock_bg_color_hex, &rt->st_network.bg);
  // Link-state variants inherit the base defaults; CSS states refine them.
  rt->st_network_connected = rt->st_network;
  rt->st_network_wifi = rt->st_network;
  rt->st_network_ethernet = rt->st_network;
  rt->st_network_disconnected = rt->st_network;
  hex_to_pixman(hide_clients_fg_color_hex, &rt->st_hide_clients.fg);
  hex_to_pixman(hide_clients_bg_color_hex, &rt->st_hide_clients.bg);
  hex_to_pixman(battery_fg_color_hex, &rt->st_battery.fg);
  hex_to_pixman(battery_bg_color_hex, &rt->st_battery.bg);

  hex_to_pixman(tray_fg_color_hex, &rt->st_tray.fg);
  hex_to_pixman(tray_bg_color_hex, &rt->st_tray.bg);

  hex_to_pixman(overview_fg_color_hex, &rt->st_overview.fg);
  hex_to_pixman(overview_bg_color_hex, &rt->st_overview.bg);

  hex_to_pixman(separator_fg_color_hex, &rt->st_separator.fg);
  hex_to_pixman(separator_bg_color_hex, &rt->st_separator.bg);

  hex_to_pixman(middle_bg_color_hex, &rt->st_bar.bg);
  hex_to_pixman(middle_bg_color_hex, &rt->st_bar.fg);
  hex_to_pixman(middle_bg_sel_color_hex, &rt->st_bar_sel.bg);
  hex_to_pixman(middle_bg_sel_color_hex, &rt->st_bar_sel.fg);

  if (!g_style_sheet.loaded)
    return;

  apply_css(&rt->st_tags[0], "tags", "active");
  apply_css(&rt->st_tags[1], "tags", "occupied");
  apply_css(&rt->st_tags[2], "tags", "urgent");
  apply_css(&rt->st_tags[3], "tags", "empty");
  apply_css(&rt->st_tags[4], "tags", "inactive");
  // Waybar-style aliases (#workspaces, #workspaces button:hover): overlay only
  // the #workspaces rules so the "*" defaults don't clobber the #tags styles.
  apply_css_resolved(&rt->st_tags[0],
                     style_resolve_module_only(&g_style_sheet, "workspaces",
                                               "active"));
  apply_css_resolved(&rt->st_tags[1],
                     style_resolve_module_only(&g_style_sheet, "workspaces",
                                               "occupied"));
  apply_css_resolved(&rt->st_tags[2],
                     style_resolve_module_only(&g_style_sheet, "workspaces",
                                               "urgent"));
  apply_css_resolved(&rt->st_tags[3],
                     style_resolve_module_only(&g_style_sheet, "workspaces",
                                               "empty"));
  apply_css_resolved(&rt->st_tags[4],
                     style_resolve_module_only(&g_style_sheet, "workspaces",
                                               "inactive"));
  Style hov_tags = style_resolve(&g_style_sheet, "tags", "hover");
  Style hov_ws =
      style_resolve_module_only(&g_style_sheet, "workspaces", "hover");
  rt->st_tag_hover_css = style_overlay(&hov_tags, &hov_ws);
  apply_css(&rt->st_layout, "layout", NULL);
  apply_css(&rt->st_title, "title", NULL);
  apply_css(&rt->st_clock, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", NULL);
  apply_css(&rt->st_clock_date, "clock", "date");
  apply_css(&rt->st_cpu, "cpu", NULL);
  apply_css(&rt->st_mem, "mem", NULL);
  // Temperature has an intentional built-in color. Apply global "*" rules for
  // layout properties, then restore the fallback colors unless the stylesheet
  // explicitly overrides #temperature. Alert states similarly start from the
  // built-in red and only apply explicit .warning / .critical declarations.
  {
    Style temp_inherited =
        style_resolve(&g_style_sheet, "temperature", NULL);
    Style temp_explicit =
        style_resolve_module_only(&g_style_sheet, "temperature", NULL);
    apply_css_resolved(&rt->st_temperature, temp_inherited);
    hex_to_pixman(temperature_fg_color_hex, &rt->st_temperature.fg);
    hex_to_pixman(temperature_bg_color_hex, &rt->st_temperature.bg);
    rt->st_temperature.bg_gradient = false;
    apply_css_resolved(&rt->st_temperature, temp_explicit);

    rt->st_temperature_warning = rt->st_temperature;
    rt->st_temperature_critical = rt->st_temperature;
    hex_to_pixman(temperature_alert_bg_color_hex,
                  &rt->st_temperature_warning.bg);
    hex_to_pixman(temperature_alert_bg_color_hex,
                  &rt->st_temperature_critical.bg);
    rt->st_temperature_warning.bg_gradient = false;
    rt->st_temperature_critical.bg_gradient = false;
    apply_css_resolved(&rt->st_temperature_warning,
                       style_resolve_state_only(&g_style_sheet, "temperature",
                                                "warning"));
    apply_css_resolved(&rt->st_temperature_critical,
                       style_resolve_state_only(&g_style_sheet, "temperature",
                                                "critical"));
  }
  apply_css(&rt->st_brightness, "brightness", NULL);
  apply_css(&rt->st_volume, "volume", NULL);
  apply_css(&rt->st_keymode, "keymode", NULL);
  apply_css(&rt->st_keyboardlayout, "keyboardlayout", NULL);
  // Network: base #network plus combinable .connected/.disconnected and
  // .wifi/.ethernet states, so a link change can restyle the module.
  {
    Style net_base = style_resolve(&g_style_sheet, "network", NULL);
    Style net_conn =
        style_resolve_module_only(&g_style_sheet, "network", "connected");
    Style net_wifi =
        style_resolve_module_only(&g_style_sheet, "network", "wifi");
    Style net_eth =
        style_resolve_module_only(&g_style_sheet, "network", "ethernet");
    Style net_disc =
        style_resolve_module_only(&g_style_sheet, "network", "disconnected");
    apply_css_resolved(&rt->st_network, net_base);
    Style net_connected = style_overlay(&net_base, &net_conn);
    apply_css_resolved(&rt->st_network_connected, net_connected);
    apply_css_resolved(&rt->st_network_wifi,
                       style_overlay(&net_connected, &net_wifi));
    apply_css_resolved(&rt->st_network_ethernet,
                       style_overlay(&net_connected, &net_eth));
    apply_css_resolved(&rt->st_network_disconnected,
                       style_overlay(&net_base, &net_disc));
  }
  apply_css(&rt->st_hide_clients, "hideclients", NULL);
  apply_css(&rt->st_battery, "battery", NULL);
  apply_css(&rt->st_overview, "overview", NULL);
  apply_css(&rt->st_separator, "separator", NULL);
  apply_css(&rt->st_tray, "tray", NULL);
  apply_css(&rt->st_bar, "bar", NULL);
  apply_css(&rt->st_bar_sel, "bar", "sel");
  for (int i = 0; i < profile->config.custom_count; i++) {
    if (!profile->config.customs[i].enabled)
      continue;
    char sel[96];
    snprintf(sel, sizeof(sel), "custom-%s", profile->config.customs[i].name);
    apply_css(&rt->st_custom[i], sel, NULL);
  }

  // The #bar margin on the screen-facing side pads the layer surface. For a
  // top bar, the same margin also offsets drawing so the gap stays above it.
  Style bar_s = style_resolve(&g_style_sheet, "bar", "");
  if (profile->config.position == 1) {
    rt->bar_top = 0;
    rt->bar_edge_margin =
        bar_s.margin_bottom_set && bar_s.margin_bottom > 0
            ? bar_s.margin_bottom
            : 0;
  } else {
    rt->bar_top = bar_s.margin_top_set && bar_s.margin_top > 0
                      ? bar_s.margin_top
                      : 0;
    rt->bar_edge_margin = rt->bar_top;
  }
  rt->bar_left = bar_s.margin_left_set ? (uint32_t)bar_s.margin_left : 0;
  rt->bar_right = bar_s.margin_right_set ? (uint32_t)bar_s.margin_right : 0;
  rt->bar_h = (uint32_t)profile->config.bar_height;
}

int main(int argc, char **argv) {
  // Honor the user's locale for strftime (e.g. Chinese month/day names).
  setlocale(LC_TIME, "");

  // Command-line overrides.
  const char *opt_config = NULL;
  const char *opt_css = NULL;
  int opt;
  while ((opt = getopt(argc, argv, "hvc:s:")) != -1) {
    switch (opt) {
      case 'h':
        print_usage(argv[0]);
        return 0;
      case 'v':
        printf("mangobar %s\n", MANGOBAR_VERSION);
        return 0;
      case 'c':
        opt_config = optarg;
        break;
      case 's':
        opt_css = optarg;
        break;
      default:
        print_usage(argv[0]);
        return 1;
    }
  }

  // Load external JSONC config (a single object or a root array of
  // profiles).
  char err[512];
  char cfg_buf[512];
  const char *cfg_file;
  if (opt_config) {
    if (access(opt_config, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read config file: %s\n", opt_config);
      return 1;
    }
    cfg_file = opt_config;
  } else {
    cfg_file = mango_config_find_default(cfg_buf, sizeof(cfg_buf));
  }
  if (cfg_file) {
    if (mango_config_set_load(&g_config_set, cfg_file, err, sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    fprintf(stderr, "Loaded config: %s\n", cfg_file);
  } else {
    if (mango_config_set_parse(&g_config_set, default_config_jsonc, err,
                               sizeof(err)) != 0) {
      fprintf(stderr, "mangobar: config error: %s\n", err);
      return 1;
    }
    fprintf(stderr, "Using built-in default config\n");
  }

  // Defensive check for an empty configuration set.
  if (g_config_set.count == 0) {
    fprintf(stderr, "mangobar: empty configuration, exiting\n");
    return 0;
  }

  // Global baseline config for shared system sampling (CPU/mem/volume/clock).
  g_cfg_ptr = &g_config_set.profiles[0].config;

  // One profile runtime per config profile.
  g_runtimes = calloc(g_config_set.count, sizeof(ProfileRuntime));
  if (!g_runtimes) {
    fprintf(stderr, "mangobar: out of memory allocating profiles\n");
    return 1;
  }

  // Load the shared CSS style sheet. A single root object keeps its inline
  // css/style path; profile arrays use shared/default CSS.
  style_sheet_init(&g_style_sheet);
  char css_buf[512];
  const char *css_file = NULL;
  MangoConfig *base = &g_config_set.profiles[0].config;
  if (opt_css) {
    if (access(opt_css, R_OK) != 0) {
      fprintf(stderr, "mangobar: cannot read css file: %s\n", opt_css);
      return 1;
    }
    css_file = opt_css;
  } else if (base->css_path[0]) {
    css_file = base->css_path;
  } else if (style_find_default_path(css_buf, sizeof(css_buf)) == 0) {
    css_file = css_buf;
  }
  if (css_file) {
    style_sheet_load(&g_style_sheet, css_file);
  } else {
    style_sheet_parse(&g_style_sheet, default_style_css);
    fprintf(stderr, "Using built-in default CSS\n");
  }

  // The font is shared across outputs; fall back to the first profile's font.
  fcft_init(FCFT_LOG_COLORIZE_AUTO, 0, FCFT_LOG_CLASS_ERROR);
  font = load_css_font(1);
  if (font) {
    g_font_from_css = true;
  } else {
    // Fall back to the config font when CSS sets no font or fails to load.
    g_font_from_css = false;
    snprintf(g_font_base, sizeof(g_font_base), "%s", base->font);
    font = fcft_from_name(1, (const char *[]){g_font_base}, NULL);
  }
  if (!font) {
    fprintf(stderr, "Failed to load fonts\n");
    return 1;
  }

  // Resolve styles and geometry for every profile.
  int min_h = font->ascent + font->descent + 4;
  for (size_t i = 0; i < g_config_set.count; i++) {
    ProfileRuntime *rt = &g_runtimes[i];
    init_profile_styles(rt, &g_config_set.profiles[i]);
    // Ensure the bar is tall enough for the text (no vertical clipping).
    if ((int)rt->bar_h < min_h)
      rt->bar_h = (uint32_t)min_h;
    // Keep tag/layout buttons at least as wide as the bar is tall.
    for (int j = 0; j < 5; j++)
      rt->st_tags[j].min_width =
          (int)rt->bar_h + rt->st_tags[j].margin_l + rt->st_tags[j].margin_r;
    rt->st_layout.min_width =
        (int)rt->bar_h + rt->st_layout.margin_l + rt->st_layout.margin_r;
  }

  display = wl_display_connect(NULL);
  if (!display)
    return 1;
  wl_list_init(&bar_list);

  struct wl_registry *registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (!compositor || !shm || !xdg_wm_base || !layer_shell || !output_manager)
    return 1;

  if (!cursor_shape_manager) {
    fprintf(stderr,
            "mangobar: compositor does not support cursor-shape-v1\n");
    return 1;
  }

  tray = tray_init(tray_set_dirty);

  ipc_connect();
  if (ipc_fd >= 0) {
    wl_display_roundtrip(display);
    ipc_subscribe();
  }
  update_system_info();
  update_custom_modules();
  pulse_init();
  udev_init();
  register_custom_signals();
  signal(SIGTERM, exit);
  signal(SIGINT, exit);
  signal(SIGCHLD, SIG_IGN); // reap action command children

  event_loop();
  if (popup.open)
    menu_close();
  if (ipc_fd >= 0)
    close(ipc_fd);
  if (tray)
    tray_destroy(tray);
  if (pa_ml) {
    atomic_store(&pa_running, false);
    pa_mainloop_wakeup(pa_ml);
    pthread_join(pulse_thread, NULL);
  }
  if (pa_ctx)
    pa_context_disconnect(pa_ctx);
  if (pa_ctx)
    pa_context_unref(pa_ctx);
  if (pa_ml)
    pa_mainloop_free(pa_ml);
  if (pulse_event_fd >= 0)
    close(pulse_event_fd);
  if (signal_fd >= 0)
    close(signal_fd);
  if (g_udev_mon)
    udev_monitor_unref(g_udev_mon);
  if (g_udev)
    udev_unref(g_udev);
  font_scale_cache_destroy();
  fcft_destroy(font);
  fcft_fini();
  wl_display_disconnect(display);
  mango_config_set_destroy(&g_config_set);
  free(g_runtimes);
  return 0;
}
