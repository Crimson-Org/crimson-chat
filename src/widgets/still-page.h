#pragma once

#include <gtk/gtk.h>

/* A page of the stack that hold_still shows */
GtkWidget *add_still_page(GtkWidget *stack);
/* The stack shows the page as a still image of how it looked, so that can leave while what was there changes */
void hold_still(GtkWidget *stack, GtkWidget *still_page);
