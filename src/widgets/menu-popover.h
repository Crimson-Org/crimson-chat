#pragma once

#include <gtk/gtk.h>

/* Keeps a popover on a widget for as long as that is on the screen, since a text never goes while it still has one. The
 * caller holds a popover that comes back with the widget */
void attach_popover(GtkWidget *popover, GtkWidget *place);
/* Opens a popover at a point of the widget, and takes it off the widget once it closed */
void open_popover_at(GtkWidget *popover, GtkWidget *widget, double x, double y);
/* Which side of the line at this height in the widget has the most room in the window */
GtkPositionType find_roomy_side(GtkWidget *widget, double y);
/* Calls back for a right click, a long press, or the Menu key or Shift+F10 on the widget or in it, which nothing in it
 * gets then. For a key, the point is the middle of what has the keyboard */
typedef void (*MenuAsked)(GtkWidget *widget, double x, double y, gpointer data);
void follow_menu_presses(GtkWidget *widget, MenuAsked asked, gpointer data);
/* Opens the menu that a right click there would open */
void ask_for_menu_at(GtkWidget *widget, double x, double y);
/* Whether the key asks for the menu of what has the keyboard */
gboolean is_menu_key(guint key, GdkModifierType state);
/* A menu to open that way, without an arrow. Its submenus open beside it, each at its own height */
GtkWidget *create_menu_popover(GMenu *menu);
