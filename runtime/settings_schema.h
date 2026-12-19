// Every setting the settings screens show (runtime/settings_schema.c): its cfg key, label, choices, help text, whether
// it is read only at the start, and the hook that puts it in effect. The tabs group them. No drawing and no state:
// the values shown and changed live in settings_model.c, the screens in menu.c.
#pragma once
#include <stddef.h>

#include "input.h"

#define N(a) (int)(sizeof a / sizeof *a)

typedef struct { const char *value, *name; } Choice;
// An action row (the Debug tab): no setting behind it. text gives the value column, step (may be NULL) is Left /
// Right, pick is Enter, A or a click on the value.
typedef struct {
    const char *(*text)(char *buf, size_t cap);
    void (*step)(int d);
    void (*pick)(void);
} Action;
typedef struct {
    const char *key;          // the cfg name
    const char *label;
    const Choice *choices;
    int n;
    const char *desc;         // wrapped to the panel
    int restart;              // read once: applies at the next start
    void (*apply)(void);      // window thread, after Apply saved the value: puts it in effect; NULL when read where used
    const Action *act;        // an action row: key, choices and n are unused
    int bind;                 // a Controls row: input.c's action bind - 1, its keys and gamepad inputs; else 0
} Row;

// The pages of the settings screen. The tab bar shows the first settings_tab_count(); Debug only when turned on, and
// Map controls, the last, never: it is opened from the Controls tab's row and has the screen to itself.
typedef struct { const char *name; const Row *rows; int n; int controls; } Tab;
extern const Tab settings_tabs[];
#define TAB_MAX 7
#define TAB_DISPLAY 1
#define TAB_CONTROLS 4
#define TAB_MAP (TAB_MAX - 1)
#define MAP_ROW 2                       // the Controls tab's Map controls row, which Back on the page returns to
#define ROWS_MAX 10                     // the rows the panel shows; a tab with more scrolls
#define ROWS_ALLOC 32                   // the most rows a tab has
int settings_tab_count(void);           // the tab bar's tabs: Debug, the last of the bar, when turned on

// The choice lists the model and the screens tell apart (row values shown with live state, typed frame limits, ...)
extern const Choice fps_choices[], window_mode_choices[], button_style_choices[], device_choices[], upscaler_choices[],
    vsync_choices[], overlay_choices[], volume_choices[], dead_choices[], sharpness_choices[], scene_choices[],
    gain_choices[], size_choices[], saturation_choices[], color_choices[];
extern const int fps_choice_count;
extern const Action settings_map_act;   // the Controls tab's Map controls row

// Provided by the settings screen (menu.c): the action rows Reset this tab and Map controls.
void settings_ui_reset_tab(void);
void settings_ui_map_open(void);
