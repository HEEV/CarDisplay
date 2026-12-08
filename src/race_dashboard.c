#include "race_dashboard.h"
#include "HEEV.c"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TRACK_LENGTH_FT 12623.03f
#define TRACK_LAPS 4
#define WING_SEGMENTS 10
/* Room for the burn/coast changes in one lap.  A mileage car cycles the
   engine often, so this is sized well past what a lap should ever need
   rather than just past what one usually does. */
#define MAX_LIVE_SEGMENTS 96

/* Palette lifted from the browser build's colors.css so the two front ends
   agree.  Translucent CSS values are pre-composited against whatever sits
   behind them: a panel is white at 30 percent over black, and a panel border
   is white at 10 percent over the panel. */
/* Screen layout.  Everything is derived from the panel size and a single
   margin so the two side columns stay mirror images of each other and the
   upper half stays centred on the dial. */
#define SCREEN_W       1024
#define SCREEN_H       600
/* The screen was designed against a 1024x600 panel.  Sizes are written in
   design pixels and scaled to the real panel height by SC().  A 16:9 panel
   is wider than the height-scaled design, and the leftover width goes into
   the outer margins and the side columns so the dial stays circular and
   the layout still fills the glass edge to edge. */
#define SC(v)          ((int32_t)lroundf((float)(v) * SCREEN_H / 600.0f))
#define SCF(v)         ((float)(v) * SCREEN_H / 600.0f)
#define XTRA           (SCREEN_W - SC(1024))
#define EDGE           (SC(36) + XTRA / 4)
#define COL_W          (SC(228) + XTRA / 4)
#define COL_LEFT_X     EDGE
#define COL_RIGHT_X    (SCREEN_W - EDGE - COL_W)
#define CARD_TOP_H     SC(195)
#define CARD_BOTTOM_H  SC(164)
#define CARD_GAP       SC(24)
#define COLUMN_H        (CARD_TOP_H + CARD_GAP + CARD_BOTTOM_H)
/* A card's border plus its padding, both sides. */
#define CARD_INSET     (2 * (SC(1) + SC(10)))

#define BOTTOM_H       SC(126)
#define BOTTOM_W       (SCREEN_W - 8)
#define BOTTOM_Y       (SCREEN_H - SC(4) - BOTTOM_H)

/* Rail geometry.  Segments need widths in pixels because a rail is usually
   only partly filled, and a percentage width would stretch them across the
   whole rail.  The rails span the drawable width of the strategy panel and
   the four lap cells divide that evenly, so widening the panel widens the
   rails with it instead of leaving them overhanging one edge. */
#define CURSOR_W       SC(3)
#define RAIL_INSET     (2 * (SC(1) + SC(1)))  /* rail border plus rail padding, both sides */
#define RAIL_FULL_W     (BOTTOM_W - CARD_INSET)
#define RAIL_LAP_STRIDE (RAIL_FULL_W / TRACK_LAPS)
#define RAIL_LAP_GAP    SC(6)
#define RAIL_LAP_W      (RAIL_LAP_STRIDE - RAIL_LAP_GAP)

/* Middle of the space left above the strategy panel. */
#define DIAL_CX        (SCREEN_W / 2)
#define DIAL_CY        (BOTTOM_Y / 2)
#define CARD_TOP_Y     (DIAL_CY - COLUMN_H / 2)
#define CARD_BOTTOM_Y  (CARD_TOP_Y + CARD_TOP_H + CARD_GAP)

/* Dial geometry, taken from the browser build's stylesheet.  Ticks sit in a
   band between radius 195 and 225, each five degrees wide on a nine degree
   pitch, sweeping ninety degrees down each side.  The solid arcs that
   replace them occupy exactly the same band so nothing shifts when the dial
   swaps between the two. */
#define DIAL_OUTER_R    SC(225)
#define DIAL_BAND       SC(30)
#define DIAL_MID_R      (DIAL_OUTER_R - DIAL_BAND / 2)
#define DIAL_BOX        (DIAL_OUTER_R * 2)
#define TICK_W          SC(18)
#define TICK_PITCH_DEG    9.0f
/* Index 0 of each wing is its lowest tick, the end the countdown starts from. */
#define WING_LEFT_BASE  137.5f
#define WING_RIGHT_BASE  38.5f

#define C_BG              0x000000  /* --color-bg */
#define C_BG_SECONDARY    0x121212  /* --color-bg-secondary, empty rail */
#define C_PANEL           0x4D4D4D  /* --color-panel-background over black */
#define C_PANEL_BORDER    0x5F5F5F  /* --color-border-gray over a panel */
#define C_TEXT            0xFFFFFF  /* --color-text */
#define C_LABEL           0x61CBF4  /* --color-text-secondary, panel headings */
#define C_TECH            0x00A8FF  /* --color-tech, track marker */
#define C_GRAY            0xB4B4B4  /* --color-gray */
#define C_GREEN_HIGHLIGHT 0x00FF88  /* --color-green-highlight */
#define C_ALERT           0xFF0000  /* --color-alert */

/* Strategy rail fills.  Burn and coast each have a lived and a planned
   colour, and the pairs are deliberately unalike so the driver can tell the
   two rails apart at a glance. */
#define C_LIVE_COAST      0x00E060  /* --color-position-real */
#define C_LIVE_BURN       0xFFD500  /* --color-gas-real */

/* Engine status pills.  Unknown is a distinct third state, not a stand-in
   for off. */
#define C_ICON_ON         0x00A338  /* --color-icon-on */
#define C_ICON_OFF        0xC00000  /* --color-icon-off */
#define C_ICON_UNKNOWN    0xB4B4B4  /* --color-icon-disabled */
#define DEG_TO_RAD 0.01745329251994329577f

/* Typography in design pixels, mapped to faces at panel size.  At the
   1024x600 panel these are one to one, so the bundled Montserrat cuts
   cover everything but the speed readout, which is generated into
   src/fonts from the same Montserrat-Medium; see that file's header for
   the exact command.  The speed readout is the browser build's 14em
   against a 16px root. */
#define FONT_TEXT      (&lv_font_montserrat_16)
#define FONT_MPH       (&lv_font_montserrat_24)
#define FONT_BIG       (&lv_font_montserrat_48)
LV_FONT_DECLARE(speed_digits_224);
#define FONT_SPEED     (&speed_digits_224)

/* A race segment is either engine-off coasting or engine-on burning. */
typedef enum { SEG_COAST, SEG_BURN } segment_type_t;
/* A planned strategy point records where the current segment finishes. */
typedef struct { float end_ft; segment_type_t type; } strategy_point_t;
/* A rendered bar segment records a width as a percentage of one lap. */
typedef struct { float pct; segment_type_t type; } progress_segment_t;
/* Where the burn/coast countdown has got to.  The browser build ran this as
   a chain of sleeps; here it is a timer whose period changes per phase. */
typedef enum {
    SEQ_IDLE,
    SEQ_BURN_COUNTDOWN,
    SEQ_BURN_HOLD,
    SEQ_COAST_COUNTDOWN,
    SEQ_COAST_HOLD,
} sequence_phase_t;

/* All object handles and persistent telemetry/race state for this one screen. */
typedef struct {
    lv_obj_t * root;
    lv_obj_t * speed_value;
    lv_obj_t * bat_percent_value;
    lv_obj_t * armed;
    lv_obj_t * running;
    lv_obj_t * disconnected;
    lv_obj_t * wind;
    lv_obj_t * wind_arrow;
    lv_obj_t * relative;
    lv_obj_t * lap_label;
    lv_obj_t * marker;
    lv_obj_t * wing[WING_SEGMENTS * 2];
    lv_obj_t * ring[2];
    lv_obj_t * engine_call;
    lv_obj_t * unit_label;
    bool engine_running;
    lv_obj_t * current_live;
    lv_obj_t * current_sim;
    lv_obj_t * lap_cursor;
    lv_obj_t * full_live[TRACK_LAPS];
    float offset_ft;
    float previous_distance_ft;
    bool reset_was_pressed;
    bool has_distance;
    bool race_complete;
    segment_type_t previous_status;
    progress_segment_t live[TRACK_LAPS][MAX_LIVE_SEGMENTS];
    uint8_t live_count[TRACK_LAPS];
    lv_timer_t * sequence_timer;
    sequence_phase_t sequence_phase;
    uint8_t sequence_step;
    uint32_t burn_step_ms;
    uint32_t coast_step_ms;
    float burn_start_mph;
    float burn_stop_mph;
    uint8_t ramp_lit;
    uint32_t ramp_rgb;
    uint32_t ramp_tick;
    float ramp_prev_speed;
    float speed_rate;
    float burn_rate;
    float coast_rate;
    uint8_t drawn_lap;
    uint8_t drawn_count;
    lv_coord_t drawn_tail;
} dashboard_t;

/* Single dashboard instance; this port intentionally exposes one full-screen UI. */
static dashboard_t dash;

/* Original SAMPLE_SIMULATION reduced to change points. */
static const strategy_point_t simulation[] = {
    { 3000, SEG_COAST }, { 5500, SEG_BURN }, { 8500, SEG_COAST },
    {10800, SEG_BURN }, {12621, SEG_COAST },
};
#define SIMULATION_POINTS (sizeof(simulation) / sizeof(simulation[0]))

/* User-supplied ShellTrackFixed samples, decimated only along straight runs.
   They are scaled once into the map viewport (225 x 120 design px) at
   startup. */
static const float track_source[][2] = {
    {226.99f,419.037f},{226.99f,369.043f},{226.080f,319.058f},{225.630f,269.062f},{224.720f,219.114f},{222.000f,169.210f},{222.000f,119.254f},
    {234.339f,100.230f},{263.765f,96.941f},{273.700f,81.020f},{271.767f,61.139f},{282.837f,33.953f},{307.226f,17.005f},{345.156f,5.000f},
    {370.217f,19.751f},{374.015f,39.006f},{374.381f,69.001f},{373.436f,86.365f},{397.948f,102.774f},{400.047f,132.236f},{400.627f,162.228f},
    {401.130f,192.221f},{401.712f,232.228f},{402.378f,252.212f},{403.087f,282.189f},{403.779f,342.196f},{404.283f,382.197f},{412.545f,408.200f},
    {441.719f,412.548f},{471.451f,414.065f},{487.118f,425.699f},{498.895f,441.167f},{528.202f,444.110f},{558.149f,442.620f},{572.626f,454.550f},
    {577.840f,473.683f},{573.312f,503.232f},{565.289f,542.412f},{549.879f,567.722f},{524.950f,583.585f},{496.144f,591.559f},{466.299f,594.090f},
    {426.301f,594.514f},{386.346f,594.399f},{379.453f,591.097f},{381.405f,551.240f},{373.077f,534.190f},{354.845f,536.124f},{326.194f,545.020f},
    {296.853f,550.395f},{267.590f,544.538f},{244.121f,526.572f},{229.982f,500.265f},{228.222f,480.612f},{227.575f,440.612f},{226.990f,419.037f}
};
#define TRACK_POINT_COUNT (sizeof(track_source) / sizeof(track_source[0]))
static lv_point_precise_t track_points[TRACK_POINT_COUNT];

static void prepare_track_points(void)
{
    /* Raw bounds: x=222..578, y=5..595. Keep aspect ratio, center in map. */
    for(size_t i = 0; i < TRACK_POINT_COUNT; i++) {
        track_points[i].x = (lv_coord_t)(SCF(67.0f) + (track_source[i][0] - 222.0f) * SCF(0.19f));
        track_points[i].y = (lv_coord_t)(SCF(2.0f) + (track_source[i][1] - 5.0f) * SCF(0.19f));
    }
}

/* Choose the live-race color for a burn or coast state. */
static lv_color_t color(segment_type_t status)
{
    return lv_color_hex(status == SEG_BURN ? C_LIVE_BURN : C_LIVE_COAST);
}

/* Create a label with the shared dashboard typography setup. */
static lv_obj_t * make_label(lv_obj_t * parent, const char * text, lv_color_t c, lv_font_t const * font)
{
    lv_obj_t * label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, c, 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

/* Create one rounded gray card used by the four side/bottom panels. */
static lv_obj_t * panel(lv_obj_t * parent)
{
    lv_obj_t * p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(C_PANEL), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, SC(16), 0);
    lv_obj_set_style_pad_all(p, SC(10), 0);
    lv_obj_set_style_border_width(p, SC(1), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(C_PANEL_BORDER), 0);
    return p;
}

/* Rebuild a progress rail from its current segment list.  content_width is
   the drawable width of the rail in pixels. */
/* One block on a rail. */
static void add_bar(lv_obj_t * host, lv_coord_t w, lv_color_t rgb, lv_opa_t opa)
{
    if(w <= 0) return;
    lv_obj_t * item = lv_obj_create(host);
    lv_obj_remove_style_all(item);
    lv_obj_set_size(item, w, LV_PCT(100));
    lv_obj_set_style_bg_color(item, rgb, 0);
    lv_obj_set_style_bg_opa(item, opa, 0);
}

static void populate_progress(lv_obj_t * host, const progress_segment_t * segments, uint8_t count,
                              lv_coord_t content_width)
{
    lv_obj_clean(host);
    lv_obj_set_layout(host, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(host, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(host, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for(uint8_t i = 0; i < count; i++) {
        if(segments[i].pct <= 0.0f) continue;
        add_bar(host, (lv_coord_t)lroundf(segments[i].pct * content_width / 100.0f),
                color(segments[i].type), LV_OPA_COVER);
    }
}


/* Create the black, bordered container behind a single progress rail. */
static lv_obj_t * progress_host(lv_obj_t * parent, lv_coord_t x, lv_coord_t y,
                                lv_coord_t width, lv_coord_t height)
{
    lv_obj_t * host = lv_obj_create(parent);
    lv_obj_remove_style_all(host);
    lv_obj_set_pos(host, x, y);
    lv_obj_set_size(host, width, height);
    lv_obj_set_style_bg_color(host, lv_color_hex(C_BG_SECONDARY), 0);
    lv_obj_set_style_bg_opa(host, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(host, lv_color_hex(C_GRAY), 0);
    lv_obj_set_style_border_width(host, SC(1), 0);
    lv_obj_set_style_pad_all(host, SC(1), 0);
    return host;
}

/* Refresh the live current-lap rail, planned rail, and four-lap summary. */
static void refresh_progress(void)
{
    uint8_t lap = 0;
    if(dash.has_distance) {
        float adjusted = LV_MAX(0.0f, dash.previous_distance_ft - dash.offset_ft);
        lap = (uint8_t)LV_MIN((int)(adjusted / TRACK_LENGTH_FT), TRACK_LAPS - 1);
    }

    /* Redrawing tears down and rebuilds every bar on both rails, which is far
       too much work to repeat for every telemetry sample.  Only the trailing
       segment creeps along between samples, so skip the rebuild until it has
       grown by a whole pixel or the shape of the lap has changed. */
    uint8_t count = dash.live_count[lap];
    lv_coord_t tail = 0;
    if(count) tail = (lv_coord_t)lroundf(dash.live[lap][count - 1].pct
                                         * (RAIL_FULL_W - RAIL_INSET) / 100.0f);
    if(lap == dash.drawn_lap && count == dash.drawn_count && tail == dash.drawn_tail) return;
    dash.drawn_lap = lap;
    dash.drawn_count = count;
    dash.drawn_tail = tail;

    /* Slide the cursor to how far through the lap the car is. */
    float done = 0.0f;
    for(uint8_t i = 0; i < dash.live_count[lap]; i++) done += dash.live[lap][i].pct;
    if(done > 100.0f) done = 100.0f;
    lv_coord_t content = RAIL_FULL_W - RAIL_INSET;
    lv_obj_set_pos(dash.lap_cursor,
                   RAIL_INSET / 2 + (lv_coord_t)lroundf(done * content / 100.0f) - CURSOR_W / 2, 0);

    /* Plan rail is static; the rail below it is the lap being driven. */
    populate_progress(dash.current_live, dash.live[lap], dash.live_count[lap],
                      RAIL_FULL_W - RAIL_INSET);

    /* Bottom row: every lap of the race, each in its own quarter-width cell. */
    for(uint8_t i = 0; i < TRACK_LAPS; i++) {
        populate_progress(dash.full_live[i], dash.live[i], dash.live_count[i],
                          RAIL_LAP_W - RAIL_INSET);
    }
}

/* Draw the planned strategy rail.  The plan does not change during a race,
   so this runs once at startup rather than on every telemetry sample. */
static void build_planned_rail(void)
{
    progress_segment_t planned[SIMULATION_POINTS];
    float start = 0.0f;
    for(uint8_t i = 0; i < SIMULATION_POINTS; i++) {
        planned[i].pct = (simulation[i].end_ft - start) * 100.0f / TRACK_LENGTH_FT;
        planned[i].type = simulation[i].type;
        start = simulation[i].end_ft;
    }
    populate_progress(dash.current_sim, planned, SIMULATION_POINTS, RAIL_FULL_W - RAIL_INSET);
}

/* Start a new race at the supplied odometer value and clear live history. */
static void reset_race(float distance, segment_type_t status)
{
    dash.offset_ft = distance;
    dash.previous_distance_ft = distance;
    dash.has_distance = true;
    dash.race_complete = false;
    /* Nothing drawn matches the cleared race, so force the next redraw. */
    dash.drawn_count = (uint8_t)-1;
    dash.previous_status = status;
    memset(dash.live_count, 0, sizeof(dash.live_count));
    dash.live_count[0] = 1;
    dash.live[0][0] = (progress_segment_t){ 0, status };
    refresh_progress();
}

/* Move the cyan vehicle marker and update the card's displayed lap number. */
static void update_track(float distance)
{
    float adjusted = LV_MAX(0.0f, distance - dash.offset_ft);
    float normalized = fmodf(adjusted, TRACK_LENGTH_FT) / TRACK_LENGTH_FT;
    float position = normalized * (float)(TRACK_POINT_COUNT - 1);
    size_t i = (size_t)position;
    float f = position - i;
    if( i >= TRACK_POINT_COUNT - 1 ) {
        i = TRACK_POINT_COUNT - 2;
        f = 1.0f;
    }
    lv_coord_t x = (lv_coord_t)(track_points[i].x + (track_points[i + 1].x - track_points[i].x) * f);
    lv_coord_t y = (lv_coord_t)(track_points[i].y + (track_points[i + 1].y - track_points[i].y) * f);
    lv_obj_set_pos(dash.marker, x - SC(7), y - SC(7));
    /* 32, not 24: "Current Lap: " is 13 characters and an int can print 11
       more, so 24 could truncate. Laps never get near that in practice, but
       gcc cannot know that and is right to complain. */
    char buf[32];
    snprintf(buf, sizeof(buf), "Current Lap: %d", (int)(adjusted / TRACK_LENGTH_FT) + 1);
    lv_label_set_text(dash.lap_label, buf);
}

/* Extend live progress by distance travelled and split it when engine state changes. */
static void append_live(float distance, segment_type_t status)
{
    if(!dash.has_distance) { reset_race(distance, status); return; }
    if(dash.race_complete) return;
    float adjusted = LV_MAX(0.0f, distance - dash.offset_ft);
    float previous = LV_MAX(0.0f, dash.previous_distance_ft - dash.offset_ft);
    uint8_t lap = (uint8_t)LV_MIN((int)(adjusted / TRACK_LENGTH_FT), TRACK_LAPS - 1);
    uint8_t prior_lap = (uint8_t)LV_MIN((int)(previous / TRACK_LENGTH_FT), TRACK_LAPS - 1);
    if(lap != prior_lap && dash.live_count[lap] == 0) {
        dash.live_count[lap] = 1;
        dash.live[lap][0] = (progress_segment_t){ 0, status };
    }
    /* Follow the state change even when there is no room left to record it,
       so a busy lap cannot leave the rail stuck reporting one colour for
       every change that comes after. */
    if(dash.previous_status != status) {
        if(dash.live_count[lap] < MAX_LIVE_SEGMENTS)
            dash.live[lap][dash.live_count[lap]++] = (progress_segment_t){ 0, status };
        dash.previous_status = status;
    }
    float delta_pct = (distance - dash.previous_distance_ft) * 100.0f / TRACK_LENGTH_FT;
    if(delta_pct > 0 && dash.live_count[lap])
        dash.live[lap][dash.live_count[lap] - 1].pct += delta_pct;
    dash.previous_distance_ft = distance;
    /* Freeze the rails once the final lap is done so the last segment stops
       growing past the end of the race. */
    if(adjusted >= TRACK_LENGTH_FT * TRACK_LAPS) dash.race_complete = true;
    refresh_progress();
}


/* Build a centered status pill and return its label so telemetry can recolor it. */
static void make_status(lv_obj_t * parent, const char * text, lv_obj_t ** target)
{
    *target = make_label(parent, text, lv_color_hex(C_TEXT), FONT_TEXT);
    lv_obj_set_width(*target, LV_PCT(100));
    lv_obj_set_style_bg_color(*target, lv_color_hex(C_ICON_UNKNOWN), 0);
    lv_obj_set_style_bg_opa(*target, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(*target, SC(8), 0);
    lv_obj_set_style_pad_ver(*target, SC(7), 0);
    lv_obj_set_style_text_align(*target, LV_TEXT_ALIGN_CENTER, 0);
}

/* The headwind arrow, drawn as a stroked polyline so it can point in any
   direction.  The car has no wind vane yet, so the browser dashboard fixed
   the direction at a pure headwind and this does the same. */
#define WIND_ARROW_BOX  SC(32)
#define WIND_ARROW_ARM  SCF(9.33f)
#define WIND_DIRECTION_DEG 180.0f
static lv_point_precise_t wind_arrow_points[5];

static void update_wind_arrow(float speed_mph)
{
    /* Lucide's arrow-up scaled into the box: up the shaft, then out along
       each barb.  The apex is visited twice so the whole glyph is a single
       stroke.  With no wind the arrow flattens into a dash. */
    static const float arrow[5][2] = {
        { 0.0f, WIND_ARROW_ARM }, { 0.0f, -WIND_ARROW_ARM }, { -WIND_ARROW_ARM, 0.0f },
        { 0.0f, -WIND_ARROW_ARM }, { WIND_ARROW_ARM, 0.0f },
    };
    static const float dash_shape[5][2] = {
        { -WIND_ARROW_ARM, 0.0f }, { WIND_ARROW_ARM, 0.0f }, { WIND_ARROW_ARM, 0.0f },
        { WIND_ARROW_ARM, 0.0f }, { WIND_ARROW_ARM, 0.0f },
    };

    bool calm = speed_mph == 0.0f;
    const float (*shape)[2] = calm ? dash_shape : arrow;
    /* Point the way the air travels, which is opposite where it comes from. */
    float a = calm ? 0.0f : fmodf(WIND_DIRECTION_DEG + 180.0f, 360.0f) * DEG_TO_RAD;
    float sn = sinf(a), cs = cosf(a);
    const float mid = WIND_ARROW_BOX / 2.0f;
    for(uint8_t i = 0; i < 5; i++) {
        wind_arrow_points[i].x = (lv_coord_t)lroundf(mid + shape[i][0] * cs - shape[i][1] * sn);
        wind_arrow_points[i].y = (lv_coord_t)lroundf(mid + shape[i][0] * sn + shape[i][1] * cs);
    }
    lv_line_set_points_mutable(dash.wind_arrow, wind_arrow_points, 5);
}

/* Colour a status pill.  A field the car has not reported is shown as
   unknown rather than being quietly reported as off. */
static void set_status(lv_obj_t * pill, bool value, bool valid)
{
    uint32_t fill = !valid ? C_ICON_UNKNOWN : (value ? C_ICON_ON : C_ICON_OFF);
    lv_obj_set_style_bg_color(pill, lv_color_hex(fill), 0);
}

/* How long the solid ring stays up once the countdown reaches the driver's
   cue, matching the browser build's five second hold. */
#define SEQUENCE_HOLD_MS 5000

/* How faintly the part of the ramp still to come is drawn. */
#define RAMP_DIM_OPA    LV_OPA_30

/* Repaint one pair of ticks, one on each wing, at a given strength.
   Position 0 is the bottom of a wing and WING_SEGMENTS-1 the top, which is
   the order the countdown works through them. */
static void paint_wing_pair(uint8_t position, uint32_t rgb, lv_opa_t opa)
{
    for(uint8_t side = 0; side < 2; side++) {
        lv_obj_t * tick = dash.wing[side * WING_SEGMENTS + position];
        lv_obj_set_style_bg_color(tick, lv_color_hex(rgb), 0);
        lv_obj_set_style_bg_opa(tick, opa, 0);
    }
}

/* Repaint every wing tick in one colour, at full strength. */
static void set_all_wings(uint32_t rgb)
{
    for(uint8_t k = 0; k < WING_SEGMENTS; k++) paint_wing_pair(k, rgb, LV_OPA_COVER);
}

/* Repaint one pair of ticks, one on each wing, at a given strength.
   Position 0 is the bottom of a wing and WING_SEGMENTS-1 the top, which is
   the order the countdown works through them. */
static void set_wing_pair(uint8_t position, uint32_t rgb)
{
    paint_wing_pair(position, rgb, LV_OPA_COVER);
}

/* How much warning the ramp gives before a call, how much of the shorter
   phase it may take up, and how hard the measured speed rate is smoothed. */
#define RAMP_SECONDS    5.0f
#define RAMP_MAX_SHARE  0.5f
#define RAMP_SMOOTHING  0.05f

/* Light the bottom `lit` ticks of each wing and rest the others.  The stack
   always grows from the bottom, so filling and emptying read as one motion
   run forwards and backwards. */
static void set_ramp(uint8_t lit, uint32_t rgb)
{
    if(lit == dash.ramp_lit && rgb == dash.ramp_rgb) return;
    dash.ramp_lit = lit;
    dash.ramp_rgb = rgb;
    /* The ticks still to come are drawn faintly in the colour heading their
       way, so the whole ramp stays on screen and the driver can judge how
       much of it is left instead of watching a few lit ticks float in the
       dark. */
    for(uint8_t k = 0; k < WING_SEGMENTS; k++)
        paint_wing_pair(k, rgb, k < lit ? LV_OPA_COVER : RAMP_DIM_OPA);
}

/* Fill the wings in proportion to how close the car is to its next engine
   call.  Coasting, the ramp climbs as speed bleeds down toward the burn
   speed, going green when it is time to light up.  Burning, it holds green
   and then falls away as speed closes on the shutoff speed. */
static void update_ramp(float speed_mph)
{
    /* A countdown cue drives the ticks itself while it runs. */
    if(dash.sequence_phase != SEQ_IDLE) return;
    if(dash.burn_stop_mph <= dash.burn_start_mph) return;

    /* Track how fast speed is moving, smoothed hard so the ramp does not
       twitch on sensor noise. */
    uint32_t now = lv_tick_get();
    float dt = (now - dash.ramp_tick) / 1000.0f;
    dash.ramp_tick = now;
    if(dt > 0.005f && dt < 1.0f) {
        float rate = (speed_mph - dash.ramp_prev_speed) / dt;
        dash.speed_rate += (rate - dash.speed_rate) * RAMP_SMOOTHING;
    }
    dash.ramp_prev_speed = speed_mph;

    /* Remember how quickly the car gains and sheds speed.  A mileage car
       picks up speed far quicker than it loses it, so the two phases are
       nothing like the same length. */
    if(dash.engine_running && dash.speed_rate > 0.05f) dash.burn_rate = dash.speed_rate;
    if(!dash.engine_running && dash.speed_rate < -0.05f) dash.coast_rate = -dash.speed_rate;

    /* Ramp over the same number of seconds at both ends, so the warning
       feels the same whichever call is coming.  Half the shorter phase is
       the ceiling: any longer and the shorter one would start counting down
       the moment it began, leaving no steady stretch in between. */
    float ramp_secs = RAMP_SECONDS;
    if(dash.burn_rate > 0.0f && dash.coast_rate > 0.0f) {
        float span = dash.burn_stop_mph - dash.burn_start_mph;
        float shortest = LV_MIN(span / dash.burn_rate, span / dash.coast_rate);
        ramp_secs = LV_MIN(RAMP_SECONDS, shortest * RAMP_MAX_SHARE);
    }

    float to_go = dash.engine_running ? dash.burn_stop_mph - speed_mph
                                      : speed_mph - dash.burn_start_mph;
    /* How fast the car is closing on whichever threshold is next. */
    float closing = dash.engine_running ? dash.speed_rate : -dash.speed_rate;

    uint8_t lit;
    if(to_go <= 0.0f) {
        lit = dash.engine_running ? 0 : WING_SEGMENTS;
    }
    else if(closing <= 0.01f || ramp_secs <= 0.0f) {
        /* Holding speed, or moving away from the call entirely. */
        lit = dash.engine_running ? WING_SEGMENTS : 0;
    }
    else {
        float part = (to_go / closing) / ramp_secs;  /* 1 a full ramp out, 0 at the call */
        if(part >= 1.0f) {
            lit = dash.engine_running ? WING_SEGMENTS : 0;
        }
        else {
            float filled = dash.engine_running ? part : 1.0f - part;
            int steps = (int)lroundf(filled * WING_SEGMENTS);
            lit = (uint8_t)LV_MAX(0, LV_MIN(WING_SEGMENTS, steps));
        }
    }

    /* Green means the engine is earning its keep, or should be lit this
       instant.  Red is the only state that asks the driver for something, so
       it shows just while coasting toward a burn and clears the moment the
       engine catches. */
    bool green = dash.engine_running || lit == WING_SEGMENTS;
    set_ramp(lit, green ? C_GREEN_HIGHLIGHT : C_ALERT);
}

static void apply_dial(void)
{
    bool solid = false;
    uint32_t rgb = C_GREEN_HIGHLIGHT;
    const char * text = "";

    /* Only a countdown cue takes the dial over now.  The rest of the time
       the wings carry the ramp, which says everything a steady banner did
       and also how far through the burn or coast the car is. */
    if(dash.sequence_phase == SEQ_BURN_HOLD) {
        solid = true; rgb = C_GREEN_HIGHLIGHT; text = "ENGINE ON";
    }
    else if(dash.sequence_phase == SEQ_COAST_HOLD) {
        solid = true; rgb = C_ALERT; text = "ENGINE OFF";
    }

    for(uint8_t i = 0; i < WING_SEGMENTS * 2; i++) {
        lv_obj_set_hidden(dash.wing[i], solid);
    }
    for(uint8_t i = 0; i < 2; i++) {
        lv_obj_set_style_arc_color(dash.ring[i], lv_color_hex(rgb), LV_PART_MAIN);
        lv_obj_set_hidden(dash.ring[i], !solid);
    }
    if(solid) {
        lv_label_set_text(dash.engine_call, text);
        lv_obj_set_style_text_color(dash.engine_call, lv_color_hex(rgb), 0);
        lv_obj_set_hidden(dash.engine_call, false);
    }
    else lv_obj_set_hidden(dash.engine_call, true);

    /* Fade the speed back behind the message so the instruction reads first. */
    lv_opa_t readout = solid ? LV_OPA_30 : LV_OPA_COVER;
    lv_obj_set_style_opa(dash.speed_value, readout, 0);
    lv_obj_set_style_opa(dash.unit_label, readout, 0);
}

/* Advance the countdown one step.  Each phase sets the period for the next. */
static void sequence_tick(lv_timer_t * timer)
{
    switch(dash.sequence_phase) {
        case SEQ_BURN_COUNTDOWN:
            set_wing_pair(dash.sequence_step, C_GREEN_HIGHLIGHT);
            if(++dash.sequence_step >= WING_SEGMENTS) {
                dash.sequence_phase = SEQ_BURN_HOLD;
                lv_timer_set_period(timer, SEQUENCE_HOLD_MS);
                apply_dial();
            }
            break;

        case SEQ_BURN_HOLD:
            dash.sequence_phase = SEQ_COAST_COUNTDOWN;
            dash.sequence_step = 0;
            lv_timer_set_period(timer, dash.coast_step_ms);
            apply_dial();
            break;

        case SEQ_COAST_COUNTDOWN:
            /* Counts down from the top of the wings, the opposite way round
               from the burn countdown. */
            set_wing_pair(WING_SEGMENTS - 1 - dash.sequence_step, C_ALERT);
            if(++dash.sequence_step >= WING_SEGMENTS) {
                dash.sequence_phase = SEQ_COAST_HOLD;
                lv_timer_set_period(timer, SEQUENCE_HOLD_MS);
                apply_dial();
            }
            break;

        case SEQ_COAST_HOLD:
        default:
            set_all_wings(C_GRAY);
            dash.sequence_phase = SEQ_IDLE;
            dash.sequence_timer = NULL;
            lv_timer_delete(timer);
            apply_dial();
            break;
    }
}

void race_dashboard_set_burn_window(float burn_start_mph, float burn_stop_mph)
{
    dash.burn_start_mph = burn_start_mph;
    dash.burn_stop_mph = burn_stop_mph;
    /* Force the next update through, whatever the ramp happened to be. */
    dash.ramp_lit = WING_SEGMENTS + 1;
}

void race_dashboard_start_sequence(uint32_t burn_ms, uint32_t coast_ms)
{
    if(!dash.root || dash.sequence_timer) return;

    /* The browser build divided the countdown by one less than the number of
       ticks, so the last tick lands as the countdown expires. */
    dash.burn_step_ms = LV_MAX(1, burn_ms / (WING_SEGMENTS - 1));
    dash.coast_step_ms = LV_MAX(1, coast_ms / (WING_SEGMENTS - 1));
    dash.sequence_phase = SEQ_BURN_COUNTDOWN;
    dash.sequence_step = 0;
    set_all_wings(C_GRAY);
    apply_dial();

    dash.sequence_timer = lv_timer_create(sequence_tick, dash.burn_step_ms, NULL);
    lv_timer_ready(dash.sequence_timer);
}

/* Construct every screen object once. Call only after LVGL/display initialization. */
void race_dashboard_create(lv_obj_t * parent)
{
    memset(&dash, 0, sizeof(dash));
    dash.root = parent;
    lv_obj_set_size(parent, SCREEN_W, SCREEN_H);

    // Display Logo at Startup (Not needed, wanted)
    lv_obj_set_style_bg_color(parent, lv_color_hex(0xFFFFFF), 0);
    lv_obj_t* image = lv_image_create(parent);
    lv_image_set_src(image, &HEEV);
    lv_obj_set_pos(image, 256, 200);
    lv_obj_set_size(image,200,200);
    lv_obj_t * label = lv_label_create(parent);
    lv_label_set_text(label, "HEEV");
    lv_obj_set_style_text_color(label, lv_color_hex(C_BG), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_48, 0);
    lv_obj_set_pos(label, 506, 220);
    lv_obj_set_style_transform_zoom(label, 650, 0);
    lv_obj_set_style_transform_width(label, 120, 0);
    lv_obj_set_style_transform_height(label, 120, 0);

    // Wait 2 seconds to show Logo
    lv_timer_handler();
    lv_sleep_ms(2000);
    lv_obj_delete(image);
    lv_obj_delete(label);

    lv_obj_set_style_bg_color(parent, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

    /* Reference layout: a column of cards down each side, an unboxed central
       speedometer, and a full-width strategy panel along the bottom.  The two
       columns are the same width and sit at the same heights, and the space
       above the strategy panel is centred on DIAL_CY, so the whole upper half
       reads as symmetric about the middle of the dial. */
    lv_obj_t * left = panel(parent);
    lv_obj_set_pos(left, COL_LEFT_X, CARD_TOP_Y);
    lv_obj_set_size(left, COL_W, CARD_TOP_H);

    lv_obj_t * left_bat_percent = panel(parent);
    lv_obj_set_pos(left_bat_percent, COL_LEFT_X, CARD_BOTTOM_Y);
    lv_obj_set_size(left_bat_percent, COL_W, CARD_BOTTOM_H);

    lv_obj_t * center = lv_obj_create(parent);
    lv_obj_remove_style_all(center);
    lv_obj_set_size(center, DIAL_BOX, DIAL_BOX);
    lv_obj_set_pos(center, DIAL_CX - DIAL_BOX / 2, DIAL_CY - DIAL_BOX / 2);

    lv_obj_t * right = panel(parent);
    lv_obj_set_pos(right, COL_RIGHT_X, CARD_TOP_Y);
    lv_obj_set_size(right, COL_W, CARD_TOP_H);

    lv_obj_t * right_status = panel(parent);
    lv_obj_set_pos(right_status, COL_RIGHT_X, CARD_BOTTOM_Y);
    lv_obj_set_size(right_status, COL_W, CARD_BOTTOM_H);

    lv_obj_t * bottom = panel(parent);
    lv_obj_set_pos(bottom, (SCREEN_W - BOTTOM_W) / 2, BOTTOM_Y);
    lv_obj_set_size(bottom, BOTTOM_W, BOTTOM_H);

    dash.lap_label = make_label(left, "Current Lap: 1", lv_color_hex(C_TEXT), FONT_TEXT);
    lv_obj_align(dash.lap_label, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t * map = lv_obj_create(left); lv_obj_remove_style_all(map); lv_obj_set_size(map, SC(225), SC(120)); lv_obj_align(map, LV_ALIGN_TOP_MID, 0, SC(28));
    prepare_track_points();
    lv_obj_t * line = lv_line_create(map); lv_line_set_points(line, track_points, TRACK_POINT_COUNT);
    lv_obj_set_size(line, LV_PCT(100), LV_PCT(100)); lv_obj_set_style_line_color(line, lv_color_hex(C_GRAY), 0);
    lv_obj_set_style_line_width(line, SC(7), 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    dash.marker = lv_obj_create(map);

    lv_obj_remove_style_all(dash.marker);
    lv_obj_set_size(dash.marker, SC(14), SC(14));
    lv_obj_set_style_bg_color(dash.marker, lv_color_hex(C_TECH), 0);
    lv_obj_set_style_bg_opa(dash.marker, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(dash.marker, LV_RADIUS_CIRCLE, 0);

    lv_obj_t * bat_percent_title = make_label(left_bat_percent, "BATTERY PERCENT", lv_color_hex(C_LABEL), FONT_TEXT);
    lv_obj_align(bat_percent_title, LV_ALIGN_TOP_MID, 0, SC(20));

    dash.bat_percent_value = make_label(left_bat_percent, "--", lv_color_hex(C_TEXT), FONT_BIG);
    lv_obj_align(dash.bat_percent_value, LV_ALIGN_CENTER, 0, SC(9));

    lv_obj_t * vunit = make_label(left_bat_percent, "%", lv_color_hex(C_TEXT), FONT_TEXT);
    lv_obj_align(vunit, LV_ALIGN_BOTTOM_MID, 0, SC(-14));

    lv_obj_t * speed_box = lv_obj_create(center);
    lv_obj_remove_style_all(speed_box);
    lv_obj_set_size(speed_box, LV_PCT(100), LV_PCT(100));

    /* Place the tick pairs around the two wings.  Each tick is rotated so its
       long axis points at the centre of the dial. */
    const float cx = DIAL_BOX / 2.0f, cy = DIAL_BOX / 2.0f;
    for(uint8_t k = 0; k < WING_SEGMENTS; k++) {
        float bearing[2] = { WING_LEFT_BASE + k * TICK_PITCH_DEG,
                             WING_RIGHT_BASE - k * TICK_PITCH_DEG };
        for(uint8_t side = 0; side < 2; side++) {
            uint8_t index = side * WING_SEGMENTS + k;
            float a = bearing[side] * DEG_TO_RAD;
            lv_obj_t * tick = lv_obj_create(speed_box);
            dash.wing[index] = tick;
            lv_obj_remove_style_all(tick);
            lv_obj_set_size(tick, TICK_W, DIAL_BAND);
            lv_obj_set_pos(tick,
                           (lv_coord_t)lroundf(cx + DIAL_MID_R * cosf(a)) - TICK_W / 2,
                           (lv_coord_t)lroundf(cy + DIAL_MID_R * sinf(a)) - DIAL_BAND / 2);
            lv_obj_set_style_bg_color(tick, lv_color_hex(C_GRAY), 0);
            lv_obj_set_style_bg_opa(tick, LV_OPA_COVER, 0);
            /* Spin each tick about its own middle.  The default pivot is the
               top-left corner, which swings every tick off the circle by a
               different amount and leaves the band lumpy and off-centre. */
            lv_obj_set_style_transform_pivot_x(tick, TICK_W / 2, 0);
            lv_obj_set_style_transform_pivot_y(tick, DIAL_BAND / 2, 0);
            lv_obj_set_style_transform_rotation(tick,
                                                (int32_t)lroundf((bearing[side] + 90.0f) * 10.0f), 0);
        }
    }

    // Solid Wings
    static const int32_t ring_span[2][2] = { { 135, 225 }, { 315, 45 } };
    for(uint8_t i = 0; i < 2; i++) {
        dash.ring[i] = lv_arc_create(speed_box);
        lv_obj_remove_style_all(dash.ring[i]);
        lv_obj_set_size(dash.ring[i], DIAL_BOX, DIAL_BOX);
        lv_obj_align(dash.ring[i], LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_arc_width(dash.ring[i], DIAL_BAND, LV_PART_MAIN);
        lv_arc_set_bg_angles(dash.ring[i], ring_span[i][0], ring_span[i][1]);
        lv_obj_set_clickable(dash.ring[i], false);
        lv_obj_set_hidden(dash.ring[i], true);
    }

    /* Centre the readout as one block: the digits, a gap, then the unit.
       The offsets account for the digits' ink sitting low in their line box. */
    dash.speed_value = make_label(speed_box, "0", lv_color_hex(C_TEXT), FONT_SPEED);
    lv_obj_align(dash.speed_value, LV_ALIGN_CENTER, 0, SC(-24));

    lv_obj_t * mph = make_label(speed_box, "MPH", lv_color_hex(C_TEXT), FONT_MPH);
    lv_obj_align(mph, LV_ALIGN_CENTER, 0, SC(93));
    dash.unit_label = mph;

    /* Sits over the dimmed speed rather than above it, so nothing shifts
       around when the dial changes state. */
    dash.engine_call = make_label(speed_box, "", lv_color_hex(C_GREEN_HIGHLIGHT), FONT_BIG);
    lv_obj_align(dash.engine_call, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_hidden(dash.engine_call, true);

    lv_obj_t * wind_title = make_label(right, "HEADWIND SPEED", lv_color_hex(C_LABEL), FONT_TEXT); lv_obj_align(wind_title, LV_ALIGN_TOP_MID, 0, SC(20));
    dash.wind = make_label(right, "0.0", lv_color_hex(C_TEXT), FONT_BIG);
    lv_obj_align(dash.wind, LV_ALIGN_CENTER, -SC(20), SC(5));

    dash.wind_arrow = lv_line_create(right);
    lv_obj_set_size(dash.wind_arrow, WIND_ARROW_BOX, WIND_ARROW_BOX);
    lv_obj_align(dash.wind_arrow, LV_ALIGN_CENTER, SC(43), SC(5));
    lv_obj_set_style_line_color(dash.wind_arrow, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_line_width(dash.wind_arrow, SC(4), 0);
    lv_obj_set_style_line_rounded(dash.wind_arrow, true, 0);
    update_wind_arrow(0.0f);

    dash.relative = make_label(right, "", lv_color_hex(C_TEXT), FONT_TEXT);
    lv_obj_set_hidden(dash.relative, true);

    dash.disconnected = make_label(parent, "Disconnected", lv_color_hex(C_TEXT), FONT_BIG);
    lv_obj_set_pos(dash.disconnected, 350, 400);
    lv_obj_set_hidden(dash.disconnected, true);

    lv_obj_t * wind_units = make_label(right, "MPH", lv_color_hex(C_TEXT), FONT_TEXT);
    lv_obj_align(wind_units, LV_ALIGN_BOTTOM_MID, 0, SC(-17));

    lv_obj_t * stitle = make_label(right_status, "ENGINE STATUS", lv_color_hex(C_LABEL), FONT_TEXT);
    lv_obj_align(stitle, LV_ALIGN_TOP_MID, 0, SC(18));

    make_status(right_status, "Armed", &dash.armed);
    lv_obj_align(dash.armed, LV_ALIGN_TOP_MID, 0, SC(58));

    make_status(right_status, "Running", &dash.running);
    lv_obj_align(dash.running, LV_ALIGN_TOP_MID, 0, SC(108));

    /* Plan on top, the run being driven directly beneath it, so a lap that
       has drifted off plan shows up as the two rails disagreeing. */
    dash.current_sim = progress_host(bottom, 0, 0, RAIL_FULL_W, SC(34));
    dash.current_live = progress_host(bottom, 0, SC(38), RAIL_FULL_W, SC(34));
    for(uint8_t i = 0; i < TRACK_LAPS; i++) dash.full_live[i] = progress_host(bottom, i * RAIL_LAP_STRIDE, SC(80), RAIL_LAP_W, SC(22));

    /* A single line through both full-width rails marking how far into the
       lap the car is.  Created last so it draws over them.  Reading straight
       down it says what the plan asked for and what the driver did. */
    dash.lap_cursor = lv_obj_create(bottom);
    lv_obj_remove_style_all(dash.lap_cursor);
    lv_obj_set_size(dash.lap_cursor, CURSOR_W, SC(72));
    lv_obj_set_pos(dash.lap_cursor, 0, 0);
    lv_obj_set_style_bg_color(dash.lap_cursor, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_opa(dash.lap_cursor, LV_OPA_COVER, 0);
    build_planned_rail();
    reset_race(0, SEG_COAST);
    update_track(0);
}

/* Apply one normalized telemetry sample to the existing UI and race state. */
void race_dashboard_set_telemetry(const race_telemetry_t * t)
{
    if(!t || !dash.root) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", (int)lroundf(t->speed_mph));
    lv_label_set_text(dash.speed_value, buf);

    snprintf(buf, sizeof(buf), "%.1f", t->airspeed_mph);
    lv_label_set_text(dash.wind, buf);
    update_wind_arrow(t->airspeed_mph);

    snprintf(buf, sizeof(buf), "%.1f", t->speed_mph - t->airspeed_mph);
    lv_label_set_text(dash.relative, buf);

    if(t->bms_valid) {
        snprintf(buf, sizeof(buf), "%d", (int)lroundf(t->soc_percent));
        lv_label_set_text(dash.bat_percent_value, buf);
    } else lv_label_set_text(dash.bat_percent_value, "--");

    set_status(dash.armed, t->engine_armed, t->engine_armed_valid);
    set_status(dash.running, t->engine_on, t->engine_on_valid);

    lv_obj_set_hidden(dash.disconnected, t->sensors_valid);

    /* An unreported engine counts as coasting, matching the browser build. */
    segment_type_t status = (t->engine_on_valid && t->engine_on) ? SEG_BURN : SEG_COAST;
    if(dash.engine_running != (status == SEG_BURN)) {
        dash.engine_running = (status == SEG_BURN);
        apply_dial();
    }
    update_ramp(t->speed_mph);

    /* Restart on the press, not for as long as the button is held down. */
    if(t->timer_reset && !dash.reset_was_pressed) reset_race(t->distance_ft, status);

    dash.reset_was_pressed = t->timer_reset;
    append_live(t->distance_ft, status);
    update_track(t->distance_ft);
}



