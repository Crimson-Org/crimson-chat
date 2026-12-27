#pragma once

#include <gtk/gtk.h>

/* Text that shows its first lines, with a button that shows all of it when there is more */
#define CRIMSON_TYPE_FOLDED_TEXT (crimson_folded_text_get_type())
G_DECLARE_FINAL_TYPE(CrimsonFoldedText, crimson_folded_text, CRIMSON, FOLDED_TEXT, GtkWidget)

GtkWidget *crimson_folded_text_new(void);
/* Another text shows folded again */
void crimson_folded_text_set_markup(CrimsonFoldedText *text, const char *markup);
void crimson_folded_text_set_lines(CrimsonFoldedText *text, int lines);
