#pragma once

#include <adwaita.h>

/* Changes the picture, the name and, for a chat, the description that everyone sees */
typedef struct {
	void (*rename)(const char *name, gpointer data);
	/* NULL when there is no description */
	void (*describe)(const char *text, gpointer data);
	/* The path of a file made for this, which its reader deletes, or empty to take the picture away */
	void (*change_picture)(const char *path, gpointer data);
} IdentityEvents;

typedef struct IdentityEditor IdentityEditor;

/* Goes on the page as its next groups, the picture and then the rows, and lives as long as they do. The rows' group is
 * returned in rows, for a row the page adds itself, or left out with NULL */
IdentityEditor *add_identity_editor(AdwPreferencesPage *page, gboolean is_space, const IdentityEvents *events,
	gpointer data, AdwPreferencesGroup **rows);
/* Shows how it is now, and leaves alone what the user is typing */
void show_identity(IdentityEditor *editor, const char *id, const char *name, const char *description, const char *avatar);
/* The server refused the last change of the picture, so the next show_identity shows the one from before */
void refuse_picture(IdentityEditor *editor);
