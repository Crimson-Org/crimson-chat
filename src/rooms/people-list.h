#pragma once

#include <adwaita.h>

#include "session/session.h"

/* What a list of people shows, and does with the one that a click or Enter picks */
typedef struct {
	/* What the row says about the person at its end, or NULL for whether they are active */
	char *(*describe)(CrimsonRoom *person);
	const char *detail_class;
	void (*open)(GtkWidget *list, CrimsonRoom *person, gpointer data);
	/* The people are members of a chat, whose groups get a heading each */
	gboolean has_groups;
	/* It fills a sidebar, and otherwise it is a card in a dialog */
	gboolean is_sidebar;
} PeopleKind;

/* Scrolls through a list of CrimsonRoom, with a dot on the picture of those who are around. Only the rows in view exist,
 * since a chat may have thousands of people */
GtkWidget *create_people_list(Session *session, GListModel *people, const PeopleKind *kind, gpointer data);
void scroll_people_to_top(GtkWidget *people_list);
