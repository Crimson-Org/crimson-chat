#pragma once

#include <gtk/gtk.h>

/* Offers what the word being typed may become, such as the people after an @, over the box to write in */
typedef struct WordPopup WordPopup;

typedef struct {
	/* Starts the word */
	gunichar mark;
	/* From this many letters on, Enter takes the first offer. Before that the user has to choose one, so Enter still sends
	 * a message that ends in the mark or a short smiley */
	int letters_to_choose;
	/* Offers what fits the letters after the mark, now or later, with the functions below */
	void (*list)(WordPopup *popup, const char *typed, gpointer data);
} WordKind;

WordPopup *create_word_popup(const WordKind *kind, GtkTextView *field, gpointer data);
void free_word_popup(WordPopup *popup);
/* It lasts as long as the popup */
GtkWidget *get_word_popover(WordPopup *popup);
/* What follows the mark before the cursor, or NULL while no such word is typed */
const char *get_typed_word(WordPopup *popup);

void clear_words(WordPopup *popup);
/* An offer looks like the content, and writes the text in place of the word. Another mark takes the first offer when the
 * word already is the whole of it */
void add_word(WordPopup *popup, GtkWidget *content, const char *text, gboolean is_whole);
int count_words(WordPopup *popup);
/* Shows the offers, or hides the popup when there are none */
void show_words(WordPopup *popup);

/* Follows the text and the cursor after a key or click of the user */
void follow_word_text(WordPopup *popup);
/* Such as when the text goes out */
void hide_words(WordPopup *popup);
/* While it shows, the arrows walk through the offers, Enter and Tab take one, and Escape hides them. Says whether the
 * popup took the key */
gboolean press_word_key(WordPopup *popup, guint key);
