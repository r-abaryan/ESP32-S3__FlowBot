/* The microphone button on the screen - see include/flowbot/lvgl_talk.h. */
#include "flowbot/lvgl_talk.h"

#ifdef FB_HAVE_LVGL

#define DOT_SIZE 14
#define LOCK_W 40
#define LOCK_H 58
#define LOCK_GAP 12 /* above the button */
#define SMALL_ICON 20
#define RING_MIN 3
#define RING_MAX 9

/* The faces' own colours. */
#define CYAN 0x22D3EE
#define GREEN 0x4ADE80
#define RED 0xF43F5E
#define WHITE 0xFFFFFF
#define DARK_CYAN 0x0E2C38
#define DARK_GREEN 0x052E16
#define DARK 0x1F2937

static lv_obj_t *shape(lv_obj_t *parent, int w, int h, uint32_t color) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(obj, (lv_coord_t)w, (lv_coord_t)h);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

static lv_obj_t *icon(fb_lvgl_talk_t *ui, lv_obj_t *parent, fb_icon_t which, int size, uint32_t color) {
    lv_img_dsc_t *image = &ui->icons[which];
    fb_icon_draw(which, size, ui->covers[which]);
    image->header.cf = LV_IMG_CF_ALPHA_8BIT;
    image->header.w = image->header.h = (uint32_t)size;
    image->data_size = (uint32_t)(size * size);
    image->data = ui->covers[which];
    lv_obj_t *obj = lv_img_create(parent);
    lv_img_set_src(obj, image);
    lv_obj_set_style_img_recolor(obj, lv_color_hex(color), 0);
    lv_obj_set_style_img_recolor_opa(obj, LV_OPA_COVER, 0);
    lv_obj_center(obj);
    return obj;
}

static void show(lv_obj_t *obj, bool shown) {
    if (shown) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void dress(fb_lvgl_talk_t *ui, fb_icon_t which, uint32_t color, uint32_t background) {
    lv_img_set_src(ui->button_icon, &ui->icons[which]);
    lv_obj_set_style_img_recolor(ui->button_icon, lv_color_hex(color), 0);
    lv_obj_set_style_bg_color(ui->button, lv_color_hex(background), 0);
    lv_obj_set_style_outline_color(ui->button, lv_color_hex(background), 0);
}

static bool has_ring(fb_talk_look_t look) {
    return look == FB_TALK_LISTENING || look == FB_TALK_LOCKED;
}

static void draw(fb_lvgl_talk_t *ui, fb_talk_look_t look) {
    bool locked = look == FB_TALK_LOCKED || look == FB_TALK_ASKING;
    show(ui->button, look != FB_TALK_HIDDEN);
    show(ui->cancel, locked);
    show(ui->lock, look == FB_TALK_LISTENING);
    /* Once the time is up, the microphone is off. */
    show(ui->dot, look == FB_TALK_LISTENING || look == FB_TALK_LEAVING || look == FB_TALK_LOCKED);
    if (locked) dress(ui, FB_ICON_SEND, DARK_GREEN, GREEN);
    else if (look == FB_TALK_LISTENING) dress(ui, FB_ICON_MICROPHONE, WHITE, RED);
    else if (look == FB_TALK_LEAVING) dress(ui, FB_ICON_CLOSE, WHITE, DARK);
    else if (look == FB_TALK_SENDING) dress(ui, FB_ICON_SEND, GREEN, DARK_GREEN);
    else dress(ui, FB_ICON_MICROPHONE, CYAN, DARK_CYAN);
    ui->look = look;
    ui->ring = has_ring(look) ? RING_MIN : 0;
    lv_obj_set_style_outline_width(ui->button, (lv_coord_t)ui->ring, 0);
}

static void put(lv_obj_t *obj, int centre_x, int centre_y) {
    lv_obj_set_pos(obj, (lv_coord_t)(centre_x - lv_obj_get_style_width(obj, 0) / 2),
                   (lv_coord_t)(centre_y - lv_obj_get_style_height(obj, 0) / 2));
}

void fb_lvgl_talk_init(fb_lvgl_talk_t *ui, lv_obj_t *parent, const fb_talk_t *talk) {
    ui->button = shape(parent, FB_TALK_SIZE, FB_TALK_SIZE, DARK_CYAN);
    put(ui->button, talk->x, talk->y);
    lv_obj_set_style_outline_opa(ui->button, LV_OPA_40, 0);
    ui->button_icon = icon(ui, ui->button, FB_ICON_MICROPHONE, FB_LVGL_ICON_SIZE, CYAN);

    ui->cancel = shape(parent, FB_TALK_SIZE, FB_TALK_SIZE, DARK);
    put(ui->cancel, talk->cancel_x, talk->y);
    icon(ui, ui->cancel, FB_ICON_CLOSE, FB_LVGL_ICON_SIZE, WHITE);
    fb_icon_draw(FB_ICON_SEND, FB_LVGL_ICON_SIZE, ui->covers[FB_ICON_SEND]);
    ui->icons[FB_ICON_SEND] = ui->icons[FB_ICON_MICROPHONE];
    ui->icons[FB_ICON_SEND].data = ui->covers[FB_ICON_SEND];

    ui->lock = shape(parent, LOCK_W, LOCK_H, DARK);
    put(ui->lock, talk->x, talk->y - FB_TALK_SIZE / 2 - LOCK_GAP - LOCK_H / 2);
    lv_obj_align(icon(ui, ui->lock, FB_ICON_LOCK, SMALL_ICON, WHITE), LV_ALIGN_TOP_MID, 0, 9);
    lv_obj_align(icon(ui, ui->lock, FB_ICON_UP, SMALL_ICON, WHITE), LV_ALIGN_BOTTOM_MID, 0, -6);

    ui->dot = shape(parent, DOT_SIZE, DOT_SIZE, RED);
    lv_obj_align(ui->dot, LV_ALIGN_TOP_RIGHT, -10, 12);
    draw(ui, FB_TALK_HIDDEN);
}

void fb_lvgl_talk_update(fb_lvgl_talk_t *ui, const fb_talk_t *talk) {
    fb_talk_look_t look = fb_talk_look(talk);
    if (look != ui->look) draw(ui, look);
    if (!has_ring(look)) return;
    int ring = RING_MIN + (int)(talk->level * (RING_MAX - RING_MIN));
    if (ring == ui->ring) return;
    lv_obj_set_style_outline_width(ui->button, (lv_coord_t)ring, 0);
    ui->ring = ring;
}

#endif /* FB_HAVE_LVGL */
/* Without LVGL there is nothing here, which C does not allow. */
typedef int fb_lvgl_talk_tu_marker_t;
