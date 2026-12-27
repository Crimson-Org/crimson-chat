#pragma once

#include <gtk/gtk.h>

/* A question before something that is hard to undo or to understand. Accepted runs only when the user agrees, with the words they typed
 * when the question asks for some, else with an empty text */
typedef struct {
	const char *title, *description;
	/* The button that agrees */
	const char *accept;
	/* What to type, or NULL when the question asks for no words */
	const char *hint;
	/* The words are a password, which nobody beside the user should read */
	gboolean is_secret;
	/* Agreeing loses nothing, so its button does not warn */
	gboolean is_harmless;
} Question;

typedef void (*QuestionAccepted)(const char *text, gpointer data);

/* The data is freed with the question */
void ask_question(GtkWidget *parent, const Question *question, QuestionAccepted accepted, gpointer data,
	GDestroyNotify free_data);
/* Asks before the server's admins hear about what has this name, and for what is wrong with it */
void ask_to_report(GtkWidget *parent, const char *name, QuestionAccepted accepted, gpointer data,
	GDestroyNotify free_data);
