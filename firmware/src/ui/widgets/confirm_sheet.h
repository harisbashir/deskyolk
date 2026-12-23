#pragma once
#include <lvgl.h>

// Modal sheet: title, body, Cancel (leading) and confirm (trailing). Neither is default.
// cancel_label renames the leading button ("Keep Printing").
void confirm_sheet_show(const char* title, const char* body, const char* confirm_label, bool destructive,
                        void (*on_confirm)(void*), void* ctx, const char* cancel_label = "Cancel");
// Close the open sheet, if any, without running its confirm action.
void confirm_sheet_dismiss();
