#pragma once

#include <gtk/gtk.h>

/* What a widget does as the user drags it, turns the wheel over it or pinches it. Each point is from the top left of the
 * widget */
typedef struct {
	void (*drag)(GtkWidget *widget, double right, double down);
	/* The steps are those of a wheel, up to zoom in */
	void (*scroll)(GtkWidget *widget, double steps, double x, double y);
	void (*pinch)(GtkWidget *widget, double growth, double x, double y);
	/* Zooms around the middle, as far for each step as a button for it does. Only the keys use it */
	void (*zoom)(GtkWidget *widget, double steps);
} HandMoves;

/* The moves must outlive the widget */
void follow_hand_moves(GtkWidget *widget, const HandMoves *moves);
/* Gives the keyboard the same moves. The arrows go further that way, and plus and minus or the Page keys zoom around the
 * middle */
void follow_move_keys(GtkWidget *widget, const HandMoves *moves);
