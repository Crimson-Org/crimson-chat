#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* The first page a new user sees, with the server filled in for matrix.org. A server with its own sign in page
 * opens it in the browser, and only other servers ask for a username and password here */
GtkWidget *create_sign_in_page(Session *session);
/* Shows what the session now holds: how the server signs people in, a sign in under way, or the browser to finish
 * it in */
void update_sign_in_page(GtkWidget *page);
void show_sign_in_problem(GtkWidget *page, const char *problem);
/* Puts the keyboard where the user goes on, at the button or the first empty field of a password server */
void focus_sign_in_page(GtkWidget *page);
/* The page comes into view, so it asks about the server again */
void enter_sign_in_page(GtkWidget *page);
