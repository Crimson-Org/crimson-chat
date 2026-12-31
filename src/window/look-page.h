#pragma once

#include <adwaita.h>

/* The page where the user makes parts of the theme in use their own, each with a switch. What is off is as the theme has
 * it, and keeps what the user picked for when it is on again */
AdwNavigationPage *create_look_page(void);
/* What the part is called there */
const char *get_look_part_title(guint part);
