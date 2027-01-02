#pragma once

#include <adwaita.h>

/* The open list of the row shows its names in full, where the toolkit cuts each off after 20 letters. The row needs an
 * expression that gives the name of an item. Gives the factory that made the list, whose "bind" can also style the label,
 * which is the first child of each item's widget */
GtkListItemFactory *show_whole_names(AdwComboRow *row);
