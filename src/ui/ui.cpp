#include "ui/ui.h"
#include <Arduino.h>
#include <dirent.h>
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include "version.h"
#include <sys/stat.h>
#include <lvgl.h>
#include <algorithm>
#include <string>
#include <vector>
#include "board_config.h"
#include "app/jobs.h"
#include "app/log.h"
#include "app/session.h"
#include "app/power.h"
#include "app/commands.h"
#include "board/battery.h"
#include "board/rgb_led.h"
#include "board/sd_card.h"
#include "core/binding.h"
#include "core/firmware_library.h"
#include "core/firmware_patcher.h"
#include "core/release_index.h"
#include "core/settings.h"
#include "net/wifi_manager.h"

namespace ui {

// ---- look ---------------------------------------------------------------------------------------
static constexpr uint32_t C_BG = 0x10141a, C_CARD = 0x1b222c, C_LINE = 0x2a3340, C_TEXT = 0xe8eaed,
                          C_DIM = 0x8a96a3, C_ACCENT = 0x4fc3f7, C_PRIMARY = 0x1565c0, C_OK = 0x66bb6a,
                          C_WARN = 0xffb300, C_ERR = 0xef5350, C_SEL = 0x1e3a5f;
#define F_SMALL (&lv_font_montserrat_14)
#define F_BODY (&lv_font_montserrat_16)
#define F_TITLE (&lv_font_montserrat_20)
#define F_BIG (&lv_font_montserrat_28)

using Fn = void (*)();

static lv_obj_t *s_body, *s_footer, *s_status;
static Fn s_tick, s_back;
static uint32_t s_seen;  // session::version() last rendered by the screen
static bool s_was_busy;

// Flow state (UI thread only)
static String s_version;     // chosen firmware version
static bool s_lbt;           // chosen region
static binding::Selection s_sel;
static bool s_save_phrase;
static String s_phrase_label;
static bool s_mismatch_shown;

static void show_home();
static void show_wait();
static void show_info();
static void show_versions();
static void show_confirm();
static void show_binding();
static void show_flashing();
static void show_done();
static void show_choose_product();
static void show_library();
static void show_backups();
static void show_settings();
static void show_wifi_list();
static void show_phrase_list();
static void show_log();
static void show_about();

// ---- building blocks -------------------------------------------------------------------------------
static lv_obj_t *label(lv_obj_t *parent, const String &text, const lv_font_t *font = F_BODY, uint32_t color = C_TEXT) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text.c_str());
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_width(l, lv_pct(100));
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}

static lv_obj_t *card(lv_obj_t *parent, uint32_t border = C_LINE) {
  lv_obj_t *c = lv_obj_create(parent);
  lv_obj_set_width(c, lv_pct(100));
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_border_color(c, lv_color_hex(border), 0);
  lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_style_radius(c, 8, 0);
  lv_obj_set_style_pad_all(c, 10, 0);
  lv_obj_set_style_pad_row(c, 4, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}

// "Key   value" line inside a card
static void kv(lv_obj_t *parent, const char *key, const String &value, uint32_t color = C_TEXT) {
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, 8, 0);
  lv_obj_t *k = lv_label_create(row);
  lv_label_set_text(k, key);
  lv_obj_set_width(k, 96);
  lv_obj_set_style_text_font(k, F_SMALL, 0);
  lv_obj_set_style_text_color(k, lv_color_hex(C_DIM), 0);
  lv_obj_t *v = lv_label_create(row);
  lv_label_set_text(v, value.length() ? value.c_str() : "-");
  lv_obj_set_flex_grow(v, 1);
  lv_label_set_long_mode(v, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_font(v, F_BODY, 0);
  lv_obj_set_style_text_color(v, lv_color_hex(color), 0);
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, bool primary = false, void *user = nullptr) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_height(b, 48);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_PRIMARY : 0x2c3542), 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, F_BODY, 0);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
  return b;
}

static lv_obj_t *footer_button(const char *text, lv_event_cb_t cb, bool primary = false, void *user = nullptr) {
  lv_obj_remove_flag(s_footer, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t *b = button(s_footer, text, cb, primary, user);
  lv_obj_set_flex_grow(b, 1);
  return b;
}

static void set_enabled(lv_obj_t *o, bool on) {
  if (on) lv_obj_remove_state(o, LV_STATE_DISABLED);
  else lv_obj_add_state(o, LV_STATE_DISABLED);
}

// A full-width tappable row with a title and an optional second line
static lv_obj_t *row(lv_obj_t *parent, const String &title, const String &sub, lv_event_cb_t cb, void *user,
                     uint32_t sub_color = C_DIM, bool selected = false, uint32_t border = C_LINE) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_width(b, lv_pct(100));
  lv_obj_set_height(b, LV_SIZE_CONTENT);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(selected ? C_SEL : C_CARD), 0);
  lv_obj_set_style_border_color(b, lv_color_hex(selected ? C_ACCENT : border), 0);
  lv_obj_set_style_border_width(b, selected || border != C_LINE ? 2 : 1, 0);
  lv_obj_set_style_pad_all(b, 10, 0);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(b, 2, 0);
  label(b, title, F_TITLE);
  if (sub.length()) label(b, sub, F_SMALL, sub_color);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
  return b;
}

static void new_screen(const char *title, Fn back) {
  lv_obj_t *scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
  lv_obj_set_style_text_color(scr, lv_color_hex(C_TEXT), 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *hdr = lv_obj_create(scr);
  lv_obj_remove_style_all(hdr);
  lv_obj_set_size(hdr, lv_pct(100), 48);
  lv_obj_set_style_bg_color(hdr, lv_color_hex(0x0b0e12), 0);
  lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(hdr, 4, 0);
  lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  s_back = back;
  if (back) {
    lv_obj_t *b = lv_button_create(hdr);
    lv_obj_set_size(b, 44, 40);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(l, F_TITLE, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, [](lv_event_t *) { if (s_back) s_back(); }, LV_EVENT_CLICKED, nullptr);
  } else {
    lv_obj_t *sp = lv_obj_create(hdr);
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 8, 1);
  }
  lv_obj_t *t = lv_label_create(hdr);
  lv_label_set_text(t, title);
  lv_obj_set_style_text_font(t, F_TITLE, 0);
  lv_obj_set_style_text_color(t, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_flex_grow(t, 1);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_height(t, lv_font_get_line_height(F_TITLE));
  s_status = lv_label_create(hdr);
  lv_obj_set_style_text_font(s_status, F_SMALL, 0);
  lv_obj_set_style_text_color(s_status, lv_color_hex(C_DIM), 0);
  lv_obj_set_style_pad_right(s_status, 6, 0);
  lv_label_set_text(s_status, "");

  s_body = lv_obj_create(scr);
  lv_obj_remove_style_all(s_body);
  lv_obj_set_width(s_body, lv_pct(100));
  lv_obj_set_flex_grow(s_body, 1);
  lv_obj_set_style_pad_all(s_body, 10, 0);
  lv_obj_set_style_pad_row(s_body, 8, 0);
  lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(s_body, LV_DIR_VER);

  s_footer = lv_obj_create(scr);
  lv_obj_remove_style_all(s_footer);
  lv_obj_set_size(s_footer, lv_pct(100), 64);
  lv_obj_set_style_pad_all(s_footer, 8, 0);
  lv_obj_set_style_pad_column(s_footer, 8, 0);
  lv_obj_set_flex_flow(s_footer, LV_FLEX_FLOW_ROW);
  lv_obj_add_flag(s_footer, LV_OBJ_FLAG_HIDDEN);

  s_tick = nullptr;
  s_seen = 0;
  lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_NONE, 0, 0, true);
}

// ---- dialogs --------------------------------------------------------------------------------------
static lv_obj_t *s_mbox;

static lv_obj_t *dialog(const char *title, const String &text) {
  if (s_mbox) lv_msgbox_close(s_mbox);
  s_mbox = lv_msgbox_create(nullptr);
  lv_obj_set_width(s_mbox, 296);
  lv_obj_set_style_bg_color(s_mbox, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_text_color(s_mbox, lv_color_hex(C_TEXT), 0);
  lv_obj_t *t = lv_msgbox_add_title(s_mbox, title);
  lv_obj_set_style_text_font(t, F_TITLE, 0);
  lv_obj_t *l = lv_msgbox_add_text(s_mbox, text.c_str());
  lv_obj_set_style_text_font(l, F_BODY, 0);
  return s_mbox;
}

static void dialog_close() {
  if (s_mbox) lv_msgbox_close(s_mbox);
  s_mbox = nullptr;
}

static lv_obj_t *dialog_button(const char *text, lv_event_cb_t cb, bool primary = false) {
  lv_obj_t *b = lv_msgbox_add_footer_button(s_mbox, text);
  lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_PRIMARY : 0x2c3542), 0);
  lv_obj_set_height(b, 44);
  lv_obj_add_event_cb(b, cb ? cb : +[](lv_event_t *) { dialog_close(); }, LV_EVENT_CLICKED, nullptr);
  return b;
}

static void message(const char *title, const String &text) {
  dialog(title, text);
  dialog_button("OK", nullptr, true);
}

// Start a background command; if something else is running, offer to stop it.
static bool start(const String &cmd) {
  if (jobs::submit(cmd.c_str())) return true;
  dialog("Busy", "Another task is running (for example a library download). Stop it first?");
  dialog_button("Keep it", nullptr);
  dialog_button("Stop it", [](lv_event_t *) {
    jobs::request_cancel();
    dialog_close();
  }, true);
  return false;
}

// ---- text entry -------------------------------------------------------------------------------------
// A form with up to two text fields, an optional checkbox and an on-screen keyboard.
struct Form {
  lv_obj_t *ta[2] = {};
  lv_obj_t *check = nullptr;
  lv_obj_t *kb = nullptr;
  void (*ok)(const String &a, const String &b, bool checked) = nullptr;
  Fn cancel = nullptr;
};
static Form s_form;

static void show_form(const char *title, const char *f1, bool pw1, const char *f2, bool pw2, const char *check,
                      bool check_on, void (*ok)(const String &, const String &, bool), Fn cancel) {
  new_screen(title, cancel);
  s_form = Form();
  s_form.ok = ok;
  s_form.cancel = cancel;
  lv_obj_set_style_pad_row(s_body, 4, 0);
  const char *names[2] = {f1, f2};
  const bool pw[2] = {pw1, pw2};
  for (int i = 0; i < 2; i++) {
    if (!names[i]) continue;
    label(s_body, names[i], F_SMALL, C_DIM);
    lv_obj_t *ta = lv_textarea_create(s_body);
    lv_obj_set_width(ta, lv_pct(100));
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, pw[i]);
    lv_textarea_set_max_length(ta, 128);
    lv_obj_set_style_text_font(ta, F_BODY, 0);
    lv_obj_add_event_cb(ta, [](lv_event_t *e) {
      if (s_form.kb) lv_keyboard_set_textarea(s_form.kb, lv_event_get_target_obj(e));
    }, LV_EVENT_FOCUSED, nullptr);
    s_form.ta[i] = ta;
  }
  if (check) {
    s_form.check = lv_checkbox_create(s_body);
    lv_checkbox_set_text(s_form.check, check);
    lv_obj_set_style_text_font(s_form.check, F_BODY, 0);
    if (check_on) lv_obj_add_state(s_form.check, LV_STATE_CHECKED);
  }
  // Keyboard docked at the bottom, in place of the footer
  s_form.kb = lv_keyboard_create(lv_obj_get_parent(s_body));
  lv_obj_set_size(s_form.kb, lv_pct(100), 200);
  lv_keyboard_set_textarea(s_form.kb, s_form.ta[0]);
  lv_obj_add_state(s_form.ta[0], LV_STATE_FOCUSED);
  lv_obj_add_event_cb(s_form.kb, [](lv_event_t *) {
    String a = s_form.ta[0] ? lv_textarea_get_text(s_form.ta[0]) : "";
    String b = s_form.ta[1] ? lv_textarea_get_text(s_form.ta[1]) : "";
    bool c = s_form.check && lv_obj_has_state(s_form.check, LV_STATE_CHECKED);
    if (s_form.ok) s_form.ok(a, b, c);
  }, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(s_form.kb, [](lv_event_t *) { if (s_form.cancel) s_form.cancel(); }, LV_EVENT_CANCEL, nullptr);
}

// ---- home -------------------------------------------------------------------------------------------
static void show_home() {
  new_screen("ELRS Pocket Flasher", nullptr);
  lv_obj_t *b = row(s_body, LV_SYMBOL_UPLOAD "  Flash receiver", "Read a receiver over its Wi-Fi and update it",
                    [](lv_event_t *) { show_wait(); }, nullptr, 0xd6e6f5, false, C_ACCENT);
  lv_obj_set_style_bg_color(b, lv_color_hex(C_PRIMARY), 0);
  lv_obj_set_style_pad_ver(b, 18, 0);
  row(s_body, LV_SYMBOL_DOWNLOAD "  Firmware library", "Releases stored on the SD card", [](lv_event_t *) { show_library(); },
      nullptr);
  row(s_body, LV_SYMBOL_SAVE "  Backups", "Firmware saved before each flash", [](lv_event_t *) { show_backups(); }, nullptr);
  row(s_body, LV_SYMBOL_SETTINGS "  Settings", "Wi-Fi, binding phrases, preferences", [](lv_event_t *) { show_settings(); },
      nullptr);
  static lv_obj_t *s_h_lib;
  s_h_lib = label(s_body, "", F_SMALL, C_ACCENT);
  lv_obj_t *info = label(s_body, "", F_SMALL, C_DIM);
  lv_label_set_text_fmt(info, "SD: %s\n%u Wi-Fi networks, %u binding phrases saved", sd_card::status_text(),
                        (unsigned)settings::wifi_list().size(), (unsigned)settings::phrase_list().size());
  jobs::hold(false);
  s_tick = [] {
    if (session::version() == s_seen) return;
    s_seen = session::version();
    String lib = session::library();
    lv_label_set_text(s_h_lib, lib.c_str());
  };
}

// ---- 2. waiting for the receiver -----------------------------------------------------------------
static lv_obj_t *s_w_title, *s_w_detail, *s_w_spin, *s_w_retry;

static void wait_start() {
  session::clear_receiver();
  session::set_stage(session::Stage::Waiting, "Power the receiver with the radio OFF. Its Wi-Fi starts after about 60 s.");
  start("read wait");
}

static void show_wait() {
  jobs::hold(true);  // pause any background download: the Wi-Fi is needed for the receiver
  new_screen("Find receiver", [] {
    jobs::request_cancel();
    show_home();
  });
  lv_obj_set_flex_align(s_body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  s_w_spin = lv_spinner_create(s_body);
  lv_obj_set_size(s_w_spin, 80, 80);
  lv_obj_set_style_margin_top(s_w_spin, 30, 0);
  s_w_title = label(s_body, "", F_TITLE);
  lv_obj_set_style_text_align(s_w_title, LV_TEXT_ALIGN_CENTER, 0);
  s_w_detail = label(s_body, "", F_BODY, C_DIM);
  lv_obj_set_style_text_align(s_w_detail, LV_TEXT_ALIGN_CENTER, 0);
  label(s_body, "Leave your radio off so the receiver does not link and stays in Wi-Fi mode.", F_SMALL, C_DIM);
  footer_button("Cancel", [](lv_event_t *) {
    jobs::request_cancel();
    show_home();
  });
  s_w_retry = footer_button("Try again", [](lv_event_t *) { wait_start(); }, true);
  lv_obj_add_flag(s_w_retry, LV_OBJ_FLAG_HIDDEN);
  wait_start();
  s_tick = [] {
    auto r = session::receiver();
    auto p = session::progress();
    const bool busy = jobs::busy();
    if (r.valid && !busy) return show_info();
    const bool failed = p.stage == session::Stage::Failed && !busy;
    lv_label_set_text(s_w_title, failed ? "Could not read the receiver" : session::stage_name(p.stage));
    lv_label_set_text(s_w_detail, p.detail.c_str());
    lv_obj_set_style_text_color(s_w_detail, lv_color_hex(failed ? C_ERR : C_DIM), 0);
    if (failed) lv_obj_add_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN);
    if (failed || (!busy && p.stage == session::Stage::Idle)) lv_obj_remove_flag(s_w_retry, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_w_retry, LV_OBJ_FLAG_HIDDEN);
  };
}

// ---- 3. receiver info -------------------------------------------------------------------------------
static uint32_t bind_border(const binding::Report &b);
static uint32_t bind_color(const binding::Report &b) {
  if (b.status == binding::Status::Unknown && !b.flashed && settings::phrase_list().empty()) return C_TEXT;
  return b.status == binding::Status::Saved ? C_OK : b.status == binding::Status::Unknown ? C_WARN : C_DIM;
}

static uint32_t bind_border(const binding::Report &b) {
  uint32_t c = bind_color(b);
  return c == C_TEXT || c == C_DIM ? C_LINE : c;
}

static String region(const elrs::DeviceInfo &i) {
  String d = i.reg_domain_low;
  if (i.reg_domain_high.length()) d += (d.length() ? " / " : "") + i.reg_domain_high;
  return d;
}

static void show_info() {
  auto r = session::receiver();
  if (!r.valid) return show_wait();
  new_screen("Receiver", show_home);
  lv_obj_t *c = card(s_body);
  label(c, r.info.product_name, F_TITLE);
  kv(c, "Version", r.info.version);
  kv(c, "Target", r.info.target);
  if (r.info.radio_type.length()) kv(c, "Radio", r.info.radio_type);
  kv(c, "Region", region(r.info));
  kv(c, "Signal", String(r.rssi) + " dBm");
  kv(c, "Home Wi-Fi", r.home_wifi ? "set" : "not set");
  lv_obj_t *b = card(s_body, bind_border(r.bind));
  label(b, "Binding", F_SMALL, C_DIM);
  label(b, r.bind.line, F_BODY, bind_color(r.bind));
  if (r.info.hardware_undefined) label(s_body, LV_SYMBOL_WARNING " Hardware layout undefined on this receiver", F_BODY, C_WARN);
  footer_button("Read again", [](lv_event_t *) { show_wait(); });
  footer_button("Choose firmware", [](lv_event_t *) {
    s_lbt = session::receiver().lbt;
    show_versions();
  }, true);
}

// ---- 4. version list ----------------------------------------------------------------------------------
static std::vector<picker::Entry> s_entries;

static void region_toggle(lv_obj_t *parent) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, lv_pct(100), 44);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(r, 8, 0);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t *l = lv_label_create(r);
  lv_label_set_text(l, "Region");
  lv_obj_set_style_text_color(l, lv_color_hex(C_DIM), 0);
  lv_obj_set_flex_grow(l, 1);
  for (int lbt = 0; lbt < 2; lbt++) {
    lv_obj_t *b = button(r, lbt ? "LBT (EU)" : "FCC", [](lv_event_t *e) {
      s_lbt = (intptr_t)lv_event_get_user_data(e);
      show_versions();
    }, s_lbt == (bool)lbt, (void *)(intptr_t)lbt);
    lv_obj_set_height(b, 40);
    lv_obj_set_width(b, 100);
  }
}

static void show_versions() {
  new_screen("Choose firmware", show_info);
  auto v = session::versions();
  auto r = session::receiver();
  s_entries = v.list;
  region_toggle(s_body);
  if (!v.valid || v.list.empty()) {
    label(s_body, "No release list yet. Connect to the internet once: Firmware library > Update list.", F_BODY, C_WARN);
    return;
  }
  for (size_t i = 0; i < s_entries.size(); i++) {
    const auto &e = s_entries[i];
    String sub;
    uint32_t col = C_DIM;
    auto add = [&](const char *t) { sub += String(sub.length() ? "  " : "") + t; };
    if (e.current) add(e.custom ? "Current (custom build)" : "Current"), col = C_OK;
    if (e.recommended) add(LV_SYMBOL_OK " Recommended"), col = C_ACCENT;
    if (e.latest) add("Latest");
    if (e.rc) add("Pre-release");
    if (e.other_major) add(LV_SYMBOL_WARNING " Major change"), col = e.recommended ? col : C_WARN;
    if (!e.custom && !e.stored) add(LV_SYMBOL_DOWNLOAD " Download");
    row(s_body, e.version, sub, e.custom ? (lv_event_cb_t) nullptr : +[](lv_event_t *ev) {
      s_version = s_entries[(intptr_t)lv_event_get_user_data(ev)].version;
      show_confirm();
    }, (void *)(intptr_t)i, col, false, e.recommended ? C_ACCENT : C_LINE);
  }
  if (v.product.isEmpty())
    label(s_body, "This receiver's product is not in a stored release, so the list is not filtered for it.", F_SMALL, C_DIM);
  (void)r;
}

// ---- 5. confirm -----------------------------------------------------------------------------------------
static const picker::Entry *entry_for(const String &v) {
  for (const auto &e : s_entries)
    if (e.version == v) return &e;
  return nullptr;
}

static void show_confirm() {
  auto r = session::receiver();
  const picker::Entry *e = entry_for(s_version);
  new_screen("Confirm", show_versions);
  lv_obj_t *c = card(s_body);
  label(c, r.info.product_name, F_BODY, C_DIM);
  lv_obj_t *big = label(c, r.info.version + "  " LV_SYMBOL_RIGHT "  " + s_version, F_BIG);
  lv_obj_set_style_text_align(big, LV_TEXT_ALIGN_CENTER, 0);
  kv(c, "Region", s_lbt ? "LBT (EU)" : "FCC");
  kv(c, "Source", e && e->stored ? "SD card" : "Internet (downloads while flashing)");
  if (e) {
    String w = picker::warning(*e, r.info.version);
    if (w.length()) label(s_body, LV_SYMBOL_WARNING " " + w, F_BODY, C_WARN);
    if (!e->stored && settings::wifi_list().empty())
      label(s_body, LV_SYMBOL_WARNING " Not on the SD card and no Wi-Fi network is saved: add one in Settings.", F_BODY, C_ERR);
  }
  if (r.lbt != s_lbt)
    label(s_body, LV_SYMBOL_WARNING " The receiver is set for " + region(r.info) + ", not this region.", F_BODY, C_WARN);
  const float v = battery::voltage();
  if (v < 3.6f)
    label(s_body, String(LV_SYMBOL_BATTERY_1 " The flasher's battery is ") + (v < 3.5f ? "too low to flash" : "low") + " (" +
                      String(v, 2) + " V). Charge it" + (v < 3.5f ? " first." : " soon."),
          F_BODY, v < 3.5f ? C_ERR : C_WARN);
  footer_button("Back", [](lv_event_t *) { show_versions(); });
  lv_obj_t *cont = footer_button("Continue", [](lv_event_t *) {
    s_sel = binding::Selection();
    s_save_phrase = false;
    show_binding();
  }, true);
  set_enabled(cont, v >= 3.5f);
}

// ---- 6. binding -------------------------------------------------------------------------------------------
static std::vector<settings::Phrase> s_phrases;
static lv_obj_t *s_b_what;

static void binding_pick(binding::Choice c, int saved) {
  s_sel.choice = c;
  s_sel.saved = saved;
  if (c != binding::Choice::New) s_sel.phrase = "";
  show_binding();
}

static void show_binding() {
  auto r = session::receiver();
  s_phrases = settings::phrase_list();
  new_screen("Binding phrase", show_confirm);
  lv_obj_t *c = card(s_body, bind_border(r.bind));
  label(c, r.bind.line, F_BODY, bind_color(r.bind));

  using C = binding::Choice;
  patcher::UidMode mode;
  uint8_t uid[6];
  String what, err;
  const bool ok = binding::resolve(s_sel, r.bind, s_phrases, mode, uid, what, err);
  if (what.length()) what[0] = toupper(what[0]);
  row(s_body, "Keep what's on the receiver", s_sel.choice == C::Keep ? what : String(), [](lv_event_t *) {
    binding_pick(C::Keep, -1);
  }, nullptr, C_ACCENT, s_sel.choice == C::Keep);
  for (size_t i = 0; i < s_phrases.size(); i++) {
    uint8_t u[6];
    patcher::phrase_uid(s_phrases[i].phrase, u);
    String title = s_phrases[i].label.length() ? s_phrases[i].label : "Phrase " + String(i + 1);
    if (r.bind.status == binding::Status::Saved && r.bind.saved == (int)i) title += "  " LV_SYMBOL_OK;
    row(s_body, title, "UID " + binding::uid_text(u), [](lv_event_t *e) {
      binding_pick(C::Saved, (intptr_t)lv_event_get_user_data(e));
    }, (void *)(intptr_t)i, C_DIM, s_sel.choice == C::Saved && s_sel.saved == (int)i);
  }
  String newsub;
  if (s_sel.choice == C::New) {
    uint8_t u[6];
    patcher::phrase_uid(s_sel.phrase, u);
    newsub = "UID " + binding::uid_text(u) + (s_save_phrase ? ", will be saved" : "");
  }
  row(s_body, LV_SYMBOL_KEYBOARD "  Enter a new phrase", newsub, [](lv_event_t *) {
    show_form("New phrase", "Binding phrase", false, "Label (to save it)", false, "Save on this device", true,
              [](const String &phrase, const String &lbl, bool save) {
                if (phrase.length()) {
                  s_sel.choice = binding::Choice::New;
                  s_sel.phrase = phrase;
                  s_sel.saved = -1;
                  s_save_phrase = save;
                  s_phrase_label = lbl;
                }
                show_binding();
              },
              show_binding);
  }, nullptr, C_DIM, s_sel.choice == C::New);
  if (binding::allowed(C::None, r.bind))
    row(s_body, "No phrase (traditional binding)",
        s_sel.choice == C::None ? what : String("Bind with the button or the Lua script"), [](lv_event_t *) {
          binding_pick(C::None, -1);
        }, nullptr, s_sel.choice == C::None ? C_ACCENT : C_DIM, s_sel.choice == C::None);
  if (!ok) s_b_what = label(s_body, err, F_SMALL, C_ERR);
  footer_button("Back", [](lv_event_t *) { show_confirm(); });
  lv_obj_t *go = footer_button(LV_SYMBOL_UPLOAD " Flash", [](lv_event_t *) {
    if (s_sel.choice == binding::Choice::New && s_save_phrase)
      settings::phrase_add(s_phrase_label.length() ? s_phrase_label : String("Phrase"), s_sel.phrase);
    session::set_binding(s_sel);
    s_mismatch_shown = false;
    session::set_stage(session::Stage::Prepare, "Starting");
    if (start("go " + s_version + (s_lbt ? " lbt" : " fcc"))) show_flashing();
  }, true);
  set_enabled(go, ok);
}

// ---- 7. flashing ---------------------------------------------------------------------------------------------
static lv_obj_t *s_f_steps[5], *s_f_title, *s_f_detail, *s_f_bar, *s_f_stop, *s_f_home;

static int step_of(session::Stage s) {
  using S = session::Stage;
  switch (s) {
    case S::Download:
    case S::Prepare: return 0;
    case S::Backup: return 1;
    case S::Upload:
    case S::Mismatch: return 2;
    case S::Rebooting: return 3;
    case S::Verify: return 4;
    case S::Done: return 5;
    default: return -1;
  }
}

static void show_flashing() {
  new_screen("Flashing", nullptr);
  const auto prefs = settings::prefs();
  static const char *names[5] = {"Prepare the image", "Back up the receiver", "Upload", "Receiver restarts",
                                 "Check the new version"};
  lv_obj_t *c = card(s_body);
  for (int i = 0; i < 5; i++) {
    s_f_steps[i] = label(c, String("   ") + names[i], F_BODY, C_DIM);
    if ((i == 1 && !prefs.backup) || (i == 4 && !prefs.verify)) lv_obj_add_flag(s_f_steps[i], LV_OBJ_FLAG_HIDDEN);
  }
  s_f_title = label(s_body, "", F_TITLE);
  s_f_bar = lv_bar_create(s_body);
  lv_obj_set_size(s_f_bar, lv_pct(100), 18);
  lv_bar_set_range(s_f_bar, 0, 100);
  s_f_detail = label(s_body, "", F_BODY, C_DIM);
  label(s_body, "Keep the receiver powered until this finishes.", F_SMALL, C_DIM);
  s_f_stop = footer_button("Stop", [](lv_event_t *) { jobs::request_cancel(); });
  s_f_home = footer_button("Home", [](lv_event_t *) { show_home(); });
  lv_obj_add_flag(s_f_home, LV_OBJ_FLAG_HIDDEN);
  s_tick = [] {
    if (session::version() == s_seen && jobs::busy()) return;
    s_seen = session::version();
    auto p = session::progress();
    const bool busy = jobs::busy();
    using S = session::Stage;
    if (p.stage == S::Done && !busy) return show_done();
    if (p.stage == S::Choose && !busy) return show_choose_product();
    const int cur = step_of(p.stage);
    for (int i = 0; i < 5; i++) {
      const char *icon = i < cur ? LV_SYMBOL_OK : i == cur ? LV_SYMBOL_RIGHT : " ";
      static const char *names[5] = {"Prepare the image", "Back up the receiver", "Upload", "Receiver restarts",
                                     "Check the new version"};
      lv_label_set_text_fmt(s_f_steps[i], "%s  %s", icon, names[i]);
      lv_obj_set_style_text_color(s_f_steps[i], lv_color_hex(i < cur ? C_OK : i == cur ? C_TEXT : C_DIM), 0);
    }
    const bool failed = p.stage == S::Failed && !busy;
    lv_label_set_text(s_f_title, failed ? "Flashing failed" : session::stage_name(p.stage));
    lv_obj_set_style_text_color(s_f_title, lv_color_hex(failed ? C_ERR : C_TEXT), 0);
    lv_label_set_text(s_f_detail, p.detail.c_str());
    lv_obj_set_style_text_color(s_f_detail, lv_color_hex(failed ? C_ERR : C_DIM), 0);
    if (p.pct >= 0 && !failed) {
      lv_obj_remove_flag(s_f_bar, LV_OBJ_FLAG_HIDDEN);
      lv_bar_set_value(s_f_bar, p.pct, LV_ANIM_OFF);
    } else {
      lv_obj_add_flag(s_f_bar, LV_OBJ_FLAG_HIDDEN);
    }
    // Stopping is safe before the upload and while waiting for the restart, not during the upload
    const bool can_stop = busy && (cur == 0 || cur == 3 || p.stage == S::Backup);
    set_enabled(s_f_stop, can_stop);
    if (!busy && (failed || p.stage == S::Idle)) {
      lv_obj_add_flag(s_f_stop, LV_OBJ_FLAG_HIDDEN);
      lv_obj_remove_flag(s_f_home, LV_OBJ_FLAG_HIDDEN);
    }
    if (p.stage == S::Mismatch && !busy && !s_mismatch_shown) {
      s_mismatch_shown = true;
      dialog("Confirm target", "The receiver says this firmware is for a different target:\n\n" + p.detail +
                                   "\n\nFlash it anyway?");
      dialog_button("Cancel", [](lv_event_t *) {
        dialog_close();
        start("abort");
      });
      dialog_button("Flash anyway", [](lv_event_t *) {
        dialog_close();
        start(settings::prefs().verify ? "confirm verify" : "confirm");
      }, true);
    }
  };
}

// ---- 7b. which receiver is this? --------------------------------------------------------------------------
// Several products share the firmware the receiver's name points to (3.x receivers often just say
// "915RX"). Those whose pins match the receiver come first; the rest are behind "Show all".
static session::Choices s_choices;
static bool s_choices_all;

static void show_choose_product() {
  s_choices = session::choices();
  new_screen("Which receiver is this?", nullptr);
  size_t n_match = 0;
  for (const auto &c : s_choices.list) n_match += c.pins_match;
  const bool all = s_choices_all || n_match == 0;
  label(s_body,
        n_match ? String(n_match) + " receivers use the same firmware and wiring as this one. Pick yours; the "
                                    "firmware is the same, only the name it shows changes."
                : String("The receiver's name fits ") + s_choices.list.size() + " products. Pick yours.",
        F_SMALL, C_DIM);
  for (size_t i = 0; i < s_choices.list.size(); i++) {
    const auto &c = s_choices.list[i];
    if (!all && !c.pins_match) continue;
    row(s_body, c.name, all && n_match && !c.pins_match ? String("Wiring differs from this receiver") : String(),
        [](lv_event_t *e) {
          const auto &c = s_choices.list[(intptr_t)lv_event_get_user_data(e)];
          s_choices_all = false;
          session::set_stage(session::Stage::Prepare, "Starting");
          if (start("go " + s_choices.version + " " + c.id + (s_choices.lbt ? " lbt" : " fcc"))) show_flashing();
        }, (void *)(intptr_t)i, C_WARN);
  }
  if (n_match && n_match < s_choices.list.size())
    row(s_body, s_choices_all ? "Show only matching receivers" : String("Show all ") + s_choices.list.size(),
        String(), [](lv_event_t *) {
          s_choices_all = !s_choices_all;
          show_choose_product();
        }, nullptr);
  footer_button("Cancel", [](lv_event_t *) {
    s_choices_all = false;
    session::set_stage(session::Stage::Idle);
    show_home();
  });
}

// ---- 8. done ---------------------------------------------------------------------------------------------------
static void show_done() {
  auto res = session::result();
  auto p = session::progress();
  new_screen("Done", nullptr);
  lv_obj_t *c = card(s_body, res.verified ? C_OK : C_LINE);
  lv_obj_t *big = label(c, res.verified ? String(LV_SYMBOL_OK " ") + p.detail : p.detail, F_TITLE, res.verified ? C_OK : C_TEXT);
  lv_obj_set_style_text_align(big, LV_TEXT_ALIGN_CENTER, 0);
  if (res.valid) kv(c, "Updated", res.from + "  " LV_SYMBOL_RIGHT "  " + res.to);
  if (!res.verified) label(s_body, "Not verified: the receiver restarts on its own; check it with Flash receiver.", F_SMALL, C_DIM);
  label(s_body, "Your radio can link to it again once it has restarted.", F_SMALL, C_DIM);
  footer_button("Home", [](lv_event_t *) { show_home(); });
  footer_button("Flash another", [](lv_event_t *) { show_wait(); }, true);
}

// ---- 9. firmware library -------------------------------------------------------------------------------------
static std::vector<releases::Release> s_rels;
static lv_obj_t *s_l_status, *s_l_list, *s_l_stop;

static void library_rows() {
  lv_obj_clean(s_l_list);
  String err;
  s_rels.clear();
  if (!releases::load_cached(s_rels, err)) {
    label(s_l_list, "No release list yet. Tap Update list (needs a saved Wi-Fi network).", F_BODY, C_WARN);
    return;
  }
  // Kept versions only (library::wanted); older releases behind a "show" row
  static bool show_all;
  int hidden = 0, old_stored = 0;
  size_t old_kb = 0;
  for (const auto &r : s_rels)
    if (!library::wanted(s_rels, r, settings::prefs().prereleases)) {
      hidden++;
      auto st = library::status(r.version);
      if (st.bytes) old_stored++, old_kb += st.bytes / 1024;
    }
  if (old_stored)
    row(s_l_list, LV_SYMBOL_TRASH "  Remove old versions",
        String(old_stored) + " older versions use " + (old_kb / 1024) + " MB. Get all no longer keeps them.",
        [](lv_event_t *) {
          dialog("Remove old versions", "Delete the stored firmware the library no longer keeps? They can still be "
                                        "downloaded from the version list when a receiver needs one.");
          dialog_button("Cancel", nullptr);
          dialog_button("Remove", [](lv_event_t *) {
            dialog_close();
            start("lib prune go");
          }, true);
        }, nullptr, C_WARN);
  for (size_t i = 0; i < s_rels.size(); i++) {
    if (!show_all && !library::wanted(s_rels, s_rels[i], settings::prefs().prereleases)) continue;
    auto st = library::status(s_rels[i].version);
    if (st.state == library::State::Partial && st.bytes == 0) st.state = library::State::None;
    String sub = st.state == library::State::Complete ? String(LV_SYMBOL_OK " Stored, ") + (st.bytes / 1024) + " KB, " + st.products + " receivers"
                 : st.state == library::State::Partial ? String("Partly downloaded (") + (st.bytes / 1024) + " KB): tap to resume"
                                                       : String("Not stored: tap to download");
    row(s_l_list, s_rels[i].version + (s_rels[i].rc ? "  (pre-release)" : ""), sub,
        st.state == library::State::Complete ? (lv_event_cb_t) nullptr : +[](lv_event_t *e) {
          start("lib get " + s_rels[(intptr_t)lv_event_get_user_data(e)].version);
        }, (void *)(intptr_t)i, st.state == library::State::Complete ? C_OK : C_DIM);
  }
  if (hidden)
    row(s_l_list, show_all ? "Hide older releases" : String("Show ") + hidden + " older releases",
        "Get all keeps 4.x, newer pre-releases and the last 3.x", [](lv_event_t *) {
          show_all = !show_all;
          library_rows();
        }, nullptr);
}

static void show_library() {
  jobs::hold(false);
  new_screen("Firmware library", show_home);
  s_l_status = label(s_body, "", F_SMALL, C_DIM);
  s_l_list = lv_obj_create(s_body);
  lv_obj_remove_style_all(s_l_list);
  lv_obj_set_size(s_l_list, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(s_l_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s_l_list, 8, 0);
  library_rows();
  footer_button("Update list", [](lv_event_t *) { start("lib index"); });
  footer_button("Get all", [](lv_event_t *) { start("lib sync"); }, true);
  s_l_stop = footer_button("Stop", [](lv_event_t *) { jobs::request_cancel(); });
  s_was_busy = jobs::busy();
  s_tick = [] {
    static uint32_t log_ver;
    static std::string log_text;
    const bool busy = jobs::busy() || jobs::background_running();
    set_enabled(s_l_stop, busy);
    if (jobs::background_running() && !jobs::busy()) {
      lv_label_set_text(s_l_status, session::library().c_str());
    } else if (busy && applog::snapshot(log_ver, log_text)) {  // last log line as progress
      size_t end = log_text.find_last_not_of('\n');
      size_t start_ = end == std::string::npos ? 0 : log_text.rfind('\n', end);
      std::string last = log_text.substr(start_ == std::string::npos ? 0 : start_ + 1);
      lv_label_set_text(s_l_status, last.c_str());
    } else if (!busy) {
      lv_label_set_text_fmt(s_l_status, "SD: %s", sd_card::status_text());
    }
    if (s_was_busy && !busy) library_rows();
    s_was_busy = busy;
  };
}

// ---- 10. backups --------------------------------------------------------------------------------------------------
static void show_backups() {
  new_screen("Backups", show_home);
  struct Item {
    String name, version, target, num, when;
    long kb;
  };
  std::vector<Item> items;
  if (DIR *d = opendir("/sdcard/elrs/backups")) {
    while (dirent *e = readdir(d)) {
      String n = e->d_name;
      if (!n.endsWith(".bin")) continue;  // the .json next to each one is its metadata
      struct stat st;
      Item it;
      it.name = n;
      it.kb = stat(("/sdcard/elrs/backups/" + n).c_str(), &st) == 0 ? (long)(st.st_size / 1024) : -1;
      if (it.kb >= 0 && st.st_mtime > 1700000000) {  // only when the clock was set
        char b[24];
        strftime(b, sizeof(b), "%Y-%m-%d %H:%M", localtime(&st.st_mtime));
        it.when = b;
      }
      // <TARGET>_<version>_<nnn>.bin
      String base = n.substring(0, n.length() - 4);
      int u2 = base.lastIndexOf('_'), u1 = u2 > 0 ? base.lastIndexOf('_', u2 - 1) : -1;
      if (u1 > 0) {
        it.target = base.substring(0, u1);
        it.version = base.substring(u1 + 1, u2);
        it.num = base.substring(u2 + 1);
      }
      items.push_back(it);
    }
    closedir(d);
  }
  std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.name > b.name; });
  if (items.empty()) label(s_body, "No backups yet. One is saved before every flash.", F_BODY, C_DIM);
  for (const auto &it : items) {
    String title = it.version.length() ? it.version + "   #" + it.num : it.name;
    String sub = (it.target.length() ? it.target + "\n" : String()) + String(it.kb) + " KB" +
                 (it.when.length() ? ", " + it.when : String());
    row(s_body, title, sub, nullptr, nullptr);
  }
  label(s_body, "Saved in /elrs/backups on the SD card: a copy of each receiver's firmware before it was flashed.", F_SMALL, C_DIM);
}

// ---- 11. settings -----------------------------------------------------------------------------------------------------
static lv_obj_t *pref_switch(lv_obj_t *parent, const char *text, bool on, lv_event_cb_t cb) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, lv_pct(100), 44);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t *l = lv_label_create(r);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, F_BODY, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
  lv_obj_set_flex_grow(l, 1);
  lv_obj_t *sw = lv_switch_create(r);
  if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return sw;
}

static void show_settings() {
  new_screen("Settings", show_home);
  row(s_body, LV_SYMBOL_WIFI "  Wi-Fi networks", String(settings::wifi_list().size()) + " saved (for downloads)",
      [](lv_event_t *) { show_wifi_list(); }, nullptr);
  row(s_body, LV_SYMBOL_EDIT "  Binding phrases", String(settings::phrase_list().size()) + " saved",
      [](lv_event_t *) { show_phrase_list(); }, nullptr);
  lv_obj_t *c = card(s_body);
  const auto p = settings::prefs();
  pref_switch(c, "Back up before flashing", p.backup, [](lv_event_t *e) {
    auto q = settings::prefs();
    q.backup = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    settings::set_prefs(q);
  });
  pref_switch(c, "Verify after flashing", p.verify, [](lv_event_t *e) {
    auto q = settings::prefs();
    q.verify = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    settings::set_prefs(q);
  });
  pref_switch(c, "Show pre-releases", p.prereleases, [](lv_event_t *e) {
    auto q = settings::prefs();
    q.prereleases = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    settings::set_prefs(q);
  });
  {
    lv_obj_t *l = label(c, "Screen brightness", F_BODY);
    lv_obj_set_style_pad_top(l, 8, 0);
    lv_obj_t *sl = lv_slider_create(c);
    lv_obj_set_width(sl, lv_pct(92));
    lv_obj_align(sl, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_margin_ver(sl, 10, 0);
    lv_slider_set_range(sl, 10, 100);
    lv_slider_set_value(sl, p.brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, [](lv_event_t *e) {
      power::preview_brightness(lv_slider_get_value(lv_event_get_target_obj(e)));
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(sl, [](lv_event_t *e) {
      auto q = settings::prefs();
      q.brightness = lv_slider_get_value(lv_event_get_target_obj(e));
      settings::set_prefs(q);
    }, LV_EVENT_RELEASED, nullptr);
  }
  row(s_body, LV_SYMBOL_LIST "  Log", "What the flasher has been doing", [](lv_event_t *) { show_log(); }, nullptr);
  row(s_body, LV_SYMBOL_POWER "  Power off", "Press BOOT to start again", [](lv_event_t *) {
    if (jobs::busy()) {
      message("Power off", "Wait for the running task to finish, or stop it first.");
      return;
    }
    dialog("Power off", "Turn the flasher off? Press the BOOT button to start it again. It also turns itself off "
                        "after 30 minutes unused on battery.");
    dialog_button("Cancel", nullptr);
    dialog_button("Power off", [](lv_event_t *) { power::power_off("Power off pressed"); }, true);
  }, nullptr);
  row(s_body, LV_SYMBOL_EYE_OPEN "  About", "", [](lv_event_t *) { show_about(); }, nullptr);
}

static size_t s_del_index;

static void show_wifi_list() {
  new_screen("Wi-Fi networks", show_settings);
  auto list = settings::wifi_list();
  if (list.empty()) label(s_body, "No networks. Add your home Wi-Fi or a phone hotspot to download firmware.", F_BODY, C_DIM);
  for (size_t i = 0; i < list.size(); i++)
    row(s_body, list[i].ssid, "Tap to remove", [](lv_event_t *e) {
      s_del_index = (intptr_t)lv_event_get_user_data(e);
      dialog("Remove network", "Forget '" + settings::wifi_list()[s_del_index].ssid + "'?");
      dialog_button("Keep", nullptr);
      dialog_button("Remove", [](lv_event_t *) {
        settings::wifi_remove(s_del_index);
        dialog_close();
        show_wifi_list();
      }, true);
    }, (void *)(intptr_t)i);
  footer_button(LV_SYMBOL_PLUS " Add network", [](lv_event_t *) {
    show_form("Add network", "Network name (SSID)", false, "Password", true, nullptr, false,
              [](const String &ssid, const String &pass, bool) {
                if (ssid.length() && !settings::wifi_add(ssid, pass)) message("Not saved", "Name up to 32, password up to 64 characters.");
                else if (ssid.length()) jobs::set_background("lib auto");  // check the library with the new network
                show_wifi_list();
              },
              show_wifi_list);
  }, true);
}

static void show_phrase_list() {
  new_screen("Binding phrases", show_settings);
  auto list = settings::phrase_list();
  if (list.empty()) label(s_body, "No phrases saved. Saved phrases are offered when flashing and used to recognise receivers.", F_BODY, C_DIM);
  for (size_t i = 0; i < list.size(); i++) {
    uint8_t u[6];
    patcher::phrase_uid(list[i].phrase, u);
    row(s_body, list[i].label.length() ? list[i].label : "Phrase " + String(i + 1), "UID " + binding::uid_text(u) + "  -  tap to remove",
        [](lv_event_t *e) {
          s_del_index = (intptr_t)lv_event_get_user_data(e);
          dialog("Remove phrase", "Remove this binding phrase from the flasher? Receivers keep theirs.");
          dialog_button("Keep", nullptr);
          dialog_button("Remove", [](lv_event_t *) {
            settings::phrase_remove(s_del_index);
            dialog_close();
            show_phrase_list();
          }, true);
        }, (void *)(intptr_t)i);
  }
  footer_button(LV_SYMBOL_PLUS " Add phrase", [](lv_event_t *) {
    show_form("Add phrase", "Label (e.g. Main radio)", false, "Binding phrase", false, nullptr, false,
              [](const String &lbl, const String &phrase, bool) {
                if (phrase.length() && !settings::phrase_add(lbl, phrase))
                  message("Not saved", "Phrase up to 128 and label up to 32 characters; at most 10 phrases.");
                show_phrase_list();
              },
              show_phrase_list);
  }, true);
}

static lv_obj_t *s_log_box, *s_log_lbl;

static void show_log() {
  new_screen("Log", show_settings);
  s_log_box = s_body;
  s_log_lbl = label(s_body, "", F_SMALL, 0xb8c4d0);
  s_tick = [] {
    static uint32_t ver;
    static std::string text;
    if (s_seen == 0) ver = 0;  // new screen: take the whole history
    s_seen = 1;
    if (applog::snapshot(ver, text)) {
      lv_label_set_text(s_log_lbl, text.c_str());
      lv_obj_update_layout(s_log_box);
      lv_obj_scroll_to_y(s_log_box, LV_COORD_MAX, LV_ANIM_OFF);
    }
  };
}

static void show_about() {
  new_screen("About", show_settings);
  lv_obj_t *c = card(s_body);
  label(c, "ELRS Pocket Flasher", F_TITLE);
  char id[9];
  kv(c, "Version", String(FLASHER_VERSION " (build ") + build_id(esp_app_get_description(), id) + ")");
  kv(c, "SD card", sd_card::status_text());
  kv(c, "Battery", String(battery::voltage(), 2) + " V, ~" + battery::percent() + "%" +
                       (power::external() ? " (USB power)" : ""));
  kv(c, "Memory", String(ESP.getFreeHeap() / 1024) + " KB free, PSRAM " + (ESP.getFreePsram() / 1024) + " KB free");
  lv_obj_t *w = label(s_body, "", F_SMALL, C_DIM);
  s_tick = [] {};
  lv_label_set_text(w, wifi_mgr::status_line().c_str());
  label(s_body, "Firmware comes from the official ExpressLRS releases. Not affiliated with ExpressLRS.", F_SMALL, C_DIM);
  struct stat st;
  if (stat("/sdcard/elrs/update/flasher.bin", &st) == 0) {
    String what = "A flasher update is on the SD card (/elrs/update/flasher.bin)";
    bool same = false;
    if (FILE *f = fopen("/sdcard/elrs/update/flasher.bin", "rb")) {
      esp_app_desc_t d;  // the app description follows the image header and the first segment header
      if (fseek(f, sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), SEEK_SET) == 0 &&
          fread(&d, 1, sizeof(d), f) == sizeof(d) && d.magic_word == ESP_APP_DESC_MAGIC_WORD) {
        char a[9], b[9];
        build_id(&d, a);
        build_id(esp_app_get_description(), b);
        same = !strcmp(a, b);
        what += same ? String(": the same build as this one.") : String(": build ") + a + ".";
      }
      fclose(f);
    }
    label(s_body, what, F_BODY, same ? C_DIM : C_ACCENT);
    if (!same) footer_button(LV_SYMBOL_DOWNLOAD " Install update", [](lv_event_t *) {
      dialog("Install update", "Install the flasher firmware from the SD card and restart? Settings and phrases are kept.");
      dialog_button("Cancel", nullptr);
      dialog_button("Install", [](lv_event_t *) {
        dialog_close();
        if (start("update")) message("Installing", "The flasher restarts when the update is installed.");
      }, true);
    }, true);
  }
}

// ---- debug screenshot ----------------------------------------------------------------------------------------------------
static void b64_line(const uint8_t *d, size_t n) {
  static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  char out[80];
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    out[o++] = T[(v >> 18) & 63];
    out[o++] = T[(v >> 12) & 63];
    out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '=';
    out[o++] = i + 2 < n ? T[v & 63] : '=';
  }
  out[o++] = '\n';
  Serial.write(out, o);
}

void screenshot() {
  lv_obj_t *scr = lv_screen_active();
  lv_draw_buf_t *shot = lv_snapshot_take(scr, LV_COLOR_FORMAT_RGB565);
  if (!shot) {
    Serial.println("SHOT FAILED");
    return;
  }
  const int w = shot->header.w, h = shot->header.h, stride = shot->header.stride;
  if (s_mbox) {  // paste the dialog (it lives on the top layer, outside the screen)
    if (lv_draw_buf_t *m = lv_snapshot_take(s_mbox, LV_COLOR_FORMAT_RGB565)) {
      lv_area_t a;
      lv_obj_get_coords(s_mbox, &a);
      for (int y = 0; y < (int)m->header.h; y++) {
        int dy = a.y1 + y;
        if (dy < 0 || dy >= h) continue;
        for (int x = 0; x < (int)m->header.w; x++) {
          int dx = a.x1 + x;
          if (dx < 0 || dx >= w) continue;
          memcpy(shot->data + dy * stride + dx * 2, m->data + y * m->header.stride + x * 2, 2);
        }
      }
      lv_draw_buf_destroy(m);
    }
  }
  Serial.printf("SHOT %d %d\n", w, h);
  std::vector<uint8_t> line(w * 2);
  for (int y = 0; y < h; y++) {
    memcpy(line.data(), shot->data + y * stride, w * 2);
    for (int x = 0; x < w * 2; x += 57) b64_line(line.data() + x, std::min(57, w * 2 - x));
  }
  Serial.println("SHOT END");
  lv_draw_buf_destroy(shot);
}

// ---- runtime ------------------------------------------------------------------------------------------------------------
void begin() {
  lv_display_t *disp = lv_display_get_default();
  lv_display_set_theme(disp, lv_theme_default_init(disp, lv_color_hex(C_PRIMARY), lv_color_hex(C_ACCENT), true, F_BODY));
  show_home();
}

void loop() {
  static uint32_t last_tick, last_status;
  const uint32_t now = millis();
  if (now - last_tick >= 100) {
    last_tick = now;
    if (s_tick) s_tick();
  }
  if (now - last_status >= 1000) {
    last_status = now;
    if (s_status) {
      int pct = battery::percent();
      const char *bat;
      bat = pct > 80 ? LV_SYMBOL_BATTERY_FULL : pct > 55 ? LV_SYMBOL_BATTERY_3 : pct > 30 ? LV_SYMBOL_BATTERY_2
                        : pct > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
      if (power::external()) bat = LV_SYMBOL_CHARGE;
      lv_label_set_text_fmt(s_status, "%s%s%s%s %d%%", jobs::busy() ? LV_SYMBOL_REFRESH " " : "",
                            jobs::background_running() ? LV_SYMBOL_DOWNLOAD " " : "",
                            sd_card::mounted() ? LV_SYMBOL_SD_CARD " " : "", bat, pct);
    }
    // LED: blue while working, red after a failure, green while joined to a receiver
    if (jobs::busy()) rgb_led_set(0, 0, RGB_LED_LEVEL);
    else if (!commands::last_ok()) rgb_led_set(RGB_LED_LEVEL, 0, 0);
    else if (wifi_mgr::on_receiver()) rgb_led_set(0, RGB_LED_LEVEL, 0);
    else rgb_led_set(0, 0, 0);
  }
}

}  // namespace ui
