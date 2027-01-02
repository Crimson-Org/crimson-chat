#pragma once

#include <adwaita.h>

/* A page of the voice window: its title, the button at the start of its header or NULL, the content that scrolls, and what
 * stays below that or NULL. The title is an AdwWindowTitle, which find_voice_title gives */
AdwNavigationPage *create_voice_page(const char *title, GtkWidget *button, GtkWidget *content, GtkWidget *bottom);
AdwWindowTitle *find_voice_title(AdwNavigationPage *page);
