#pragma once

#include <gtk/gtk.h>

#include "emoji/tile-preview.h"
#include "media/media-cache.h"

/* A search over a grid of small buttons to pick from, in sections with a button for each below. Only the rows in sight
 * have widgets, so thousands of tiles open at once */
typedef struct TileGrid TileGrid;

#define NO_SECTION (-1)
#define TILE_GRID_WIDTH 352
#define MOST_TILE_COLUMNS 8

typedef struct {
	const char *title;
	/* The icon of its button, or the request of a picture for it */
	const char *icon, *picture;
	/* One whose tiles speak for themselves, though its button still names it */
	gboolean is_untitled;
	/* A switch beside the title, or NULL for none */
	const char *switch_text;
	gboolean is_on;
} TileSection;

/* What the tiles are. Each pick and question tells whether it came from a click, or else from a key */
typedef struct {
	int columns;
	const char *css_class, *search_hint;
	/* What the grid says when it has no tiles, or NULL while they are on their way */
	const char *(*describe_empty)(gboolean is_search, gpointer data);
	/* Adds each TileSection, whose texts must last until the next time. It runs whenever the grid opens */
	void (*add_sections)(GArray *sections, gpointer data);
	/* Adds the tiles that the search finds, or all of them for an empty one, with add_tiles */
	void (*list)(TileGrid *grid, const char *search, gpointer data);
	/* What a button shows its tile with, at the size of the button whatever it asks for */
	GtkWidget *(*create)(void);
	/* Shows the tile, or nothing for NULL */
	void (*fill)(GtkWidget *button, GtkWidget *content, gpointer tile, gpointer data);
	void (*pick)(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data);
	/* A right click, a long press or the Menu key, or NULL when these do nothing */
	void (*ask)(GtkWidget *button, gpointer tile, gboolean is_click, gpointer data);
	/* What shows in full size while the user holds the tile with the mouse */
	void (*preview)(gpointer tile, TilePreview *preview);
	void (*switch_section)(int section, gboolean is_on, gpointer data);
	/* The last tiles come near, or NULL when the list is always whole */
	void (*show_more)(gpointer data);
} TileKind;

TileGrid *create_tile_grid(const TileKind *kind, MediaCache *media, gpointer data);
GtkWidget *get_tile_grid_widget(TileGrid *grid);
/* Puts a button or a label at the end of the row with the sections */
void add_tile_action(TileGrid *grid, GtkWidget *action);
/* The tiles must last until the next listing, or until the grid leaves the screen */
void add_tiles(TileGrid *grid, int section, const GPtrArray *tiles);
/* Lists the tiles again after they changed, at the same place */
void list_tiles_again(TileGrid *grid);
/* Opens a popover over a button of the grid, and then gives the keyboard back to what had it */
void open_over_tile(TileGrid *grid, GtkWidget *button, GtkWidget *popover);
/* Opens a button over a tile, which hands on the code of what the tile stands for */
typedef void (*TileActed)(const char *code, gpointer data);
void offer_over_tile(TileGrid *grid, GtkWidget *tile, const char *label, const char *code, TileActed acted, gpointer data);
/* Moves the keyboard from the search to the widget */
void leave_keyboard_to(TileGrid *grid, GtkWidget *widget);
