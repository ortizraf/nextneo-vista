// Kit de UI da P4: o mesmo visual da S3, com tamanhos em dp() (mesmo tamanho físico).
#include <Arduino.h>
#include <string.h>
#include "app_screens.h"
#include "core/text_utils.h"

void setLabelIfChanged(lv_obj_t *label, const char *text) {
  if (!label || !text) return;
  char safe[256];
  text = uiSafeText(text, safe, sizeof safe);
  const char *current = lv_label_get_text(label);
  if (current && strcmp(current, text) == 0) return;  // avoid needless invalidation/redraw
  lv_label_set_text(label, text);
}

// Style setters always re-layout/redraw, even with the same value: skip when unchanged.
void setTextColorIfChanged(lv_obj_t *obj, uint32_t hex) {
  if (!obj) return;
  const lv_color_t c = lv_color_hex(hex);
  if (!lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), c)) lv_obj_set_style_text_color(obj, c, 0);
}

void setColorIfChanged(lv_obj_t *obj, lv_style_prop_t prop, lv_color_t color, lv_style_selector_t selector) {
  if (!obj) return;
  if (lv_color_eq(lv_obj_get_style_prop(obj, (lv_part_t)(selector & 0xFF0000), prop).color, color)) return;
  lv_style_value_t v; v.color = color;
  lv_obj_set_local_style_prop(obj, prop, v, selector);
}

lv_obj_t *makeLabel(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color) {
  lv_obj_t *label = lv_label_create(parent);
  lv_label_set_text(label, txt);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
  return label;
}

lv_obj_t *makeCard(lv_obj_t *parent, int w, int h) {
  lv_obj_t *card = lv_obj_create(parent);
  lv_obj_set_size(card, w, h);
  lv_obj_set_style_bg_color(card, lv_color_hex(0x243247), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_70, 0);
  lv_obj_set_style_border_width(card, 0, 0);
  lv_obj_set_style_radius(card, dp(16), 0);
  lv_obj_set_style_pad_all(card, dp(8), 0);
  lv_obj_set_scrollable(card, false);
  return card;
}

// The one back button of the app: same physical size (dp(40) x dp(34)), position and "glass" look on
// every screen. Screens must not restyle or move it.
static void backPressFx(lv_event_t *e) {
  lv_obj_t *b = (lv_obj_t *)lv_event_get_target(e);
  const bool down = lv_event_get_code(e) == LV_EVENT_PRESSED;
  lv_obj_set_style_bg_opa(b, down ? LV_OPA_70 : LV_OPA_40, LV_PART_MAIN);
}
lv_obj_t *addBackButton(lv_obj_t *parent) {
  lv_obj_t *back = lv_button_create(parent);
  lv_obj_set_size(back, dp(40), dp(34));
  lv_obj_set_pos(back, dp(4), dp(4));
  lv_obj_set_style_bg_color(back, lv_color_hex(0x0A1220), LV_PART_MAIN);
  lv_obj_set_style_bg_grad_dir(back, LV_GRAD_DIR_NONE, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(back, LV_OPA_40, LV_PART_MAIN);           // translucent, readable on any background
  lv_obj_set_style_border_color(back, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
  lv_obj_set_style_border_opa(back, LV_OPA_30, LV_PART_MAIN);       // thin light rim, like iOS glass buttons
  lv_obj_set_style_border_width(back, 1, LV_PART_MAIN);
  lv_obj_set_style_radius(back, dp(12), LV_PART_MAIN);
  lv_obj_set_style_shadow_width(back, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(back, 0, LV_PART_MAIN);
  lv_obj_set_style_bg_color(back, lv_color_hex(0x0A1220), LV_STATE_PRESSED);
  lv_obj_add_event_cb(back, backPressFx, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(back, backPressFx, LV_EVENT_RELEASED, NULL);
  lv_obj_add_event_cb(back, backPressFx, LV_EVENT_PRESS_LOST, NULL);
  lv_obj_add_event_cb(back, [](lv_event_t *) { switchScreen(SCREEN_MENU); }, LV_EVENT_CLICKED, NULL);
  lv_obj_t *arrow = lv_label_create(back);
  lv_label_set_text(arrow, LV_SYMBOL_LEFT);
  lv_obj_set_style_text_font(arrow, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(arrow, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(arrow);
  lv_obj_set_clickable(arrow, false);
  return back;
}

void renderWifiIndicator(lv_obj_t *icon, bool up) {
  lv_obj_set_style_text_color(icon, up ? lv_color_hex(0x42D392) : lv_color_hex(0xF07878), 0);
}
