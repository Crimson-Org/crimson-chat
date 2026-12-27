#pragma once

#include <adwaita.h>

/* The dialog only shows something of the open chat, so it closes with that */
void keep_over_chat(AdwDialog *dialog);
/* Closes the open dialogs, the newest first, or only those about the open chat */
void close_dialogs(AdwApplicationWindow *window, gboolean only_over_chat);
