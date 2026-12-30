#pragma once

#include <gtk/gtk.h>

/* Where the view of a chat stands: at its newest message, or where the user scrolled to. A chat shorter than the view
 * sits at the bottom, over the box to write in, as in Telegram */
typedef struct ChatPlace ChatPlace;

ChatPlace *create_chat_place(GtkWidget *view, GtkAdjustment *adjustment);
void free_chat_place(ChatPlace *place);
/* Puts the view in place once its rows have their height */
void settle_chat_place(ChatPlace *place, gboolean is_at_bottom);
/* Goes to the place that many pixels under the top of the chat, or over it for less than 0 */
void go_to_place(ChatPlace *place, double target);
/* Slides to the newest message over this distance */
void slide_to_end(ChatPlace *place, double distance);
/* This many messages were added at the bottom, which slide in once their rows have their height */
void expect_arrival(ChatPlace *place, guint count);
/* How far a slide still is from the newest message */
double get_slide_distance(ChatPlace *place);
/* Leaves the view where it is */
void stop_sliding(ChatPlace *place);
