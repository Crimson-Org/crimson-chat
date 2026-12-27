#include "conversation/word-popup.h"
#include "spelling/spell-check.h"
#include "widgets/menu-popover.h"

struct WordPopup {
	const WordKind *kind;
	gpointer data;
	GtkTextView *field;
	GtkWidget *popover, *list;
	char *typed;
	int count;
};


/* The mark of the word before the cursor, when it starts a word, so neither a mail address nor a time counts */
static gboolean find_word(WordPopup *popup, GtkTextIter *start, GtkTextIter *cursor) {
	const int LONGEST = 40;
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(popup->field);

	gtk_text_buffer_get_iter_at_mark(buffer, cursor, gtk_text_buffer_get_insert(buffer));
	*start = *cursor;
	for (int length = 0; length < LONGEST && gtk_text_iter_backward_char(start); length++) {
		gunichar letter = gtk_text_iter_get_char(start);
		if (g_unichar_isspace(letter))
			return FALSE;
		if (letter != popup->kind->mark)
			continue;
		GtkTextIter before = *start;
		return !gtk_text_iter_backward_char(&before) || !g_unichar_isalnum(gtk_text_iter_get_char(&before));
	}
	return FALSE;
}


GtkWidget *get_word_popover(WordPopup *popup) {
	return popup->popover;
}


const char *get_typed_word(WordPopup *popup) {
	return popup->typed;
}


void hide_words(WordPopup *popup) {
	g_clear_pointer(&popup->typed, g_free);
	gtk_popover_popdown(GTK_POPOVER(popup->popover));
}


static void take_word(WordPopup *popup, GtkListBoxRow *row) {
	GtkTextBuffer *buffer = gtk_text_view_get_buffer(popup->field);
	g_autofree char *text = g_strdup(g_object_get_data(G_OBJECT(row), "text"));
	GtkTextIter start, cursor;

	if (!find_word(popup, &start, &cursor))
		return;
	hide_words(popup);
	gtk_text_buffer_begin_user_action(buffer);
	gtk_text_buffer_delete(buffer, &start, &cursor);
	gtk_text_buffer_insert(buffer, &start, text, -1);
	cursor = start;
	gtk_text_iter_backward_chars(&start, (int)g_utf8_strlen(text, -1));
	trust_words(&start, &cursor);
	gtk_text_buffer_end_user_action(buffer);
	gtk_widget_grab_focus(GTK_WIDGET(popup->field));
}


static void click_word(GtkListBox *list, GtkListBoxRow *row, WordPopup *popup) {
	take_word(popup, row);
}


void clear_words(WordPopup *popup) {
	gtk_list_box_remove_all(GTK_LIST_BOX(popup->list));
	popup->count = 0;
}


void add_word(WordPopup *popup, GtkWidget *content, const char *text, gboolean is_whole) {
	GtkWidget *row = gtk_list_box_row_new();

	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), content);
	g_object_set_data_full(G_OBJECT(row), "text", g_strdup(text), g_free);
	g_object_set_data(G_OBJECT(row), "is-whole", GINT_TO_POINTER(is_whole));
	gtk_list_box_append(GTK_LIST_BOX(popup->list), row);
	popup->count++;
}


int count_words(WordPopup *popup) {
	return popup->count;
}


static void point_at_word(WordPopup *popup) {
	GtkTextIter start, cursor;
	GdkRectangle place;

	if (!find_word(popup, &start, &cursor))
		return;
	gtk_text_view_get_iter_location(popup->field, &start, &place);
	gtk_text_view_buffer_to_window_coords(popup->field, GTK_TEXT_WINDOW_WIDGET, place.x, place.y, &place.x, &place.y);
	gtk_popover_set_pointing_to(GTK_POPOVER(popup->popover), &place);
	gtk_popover_set_position(GTK_POPOVER(popup->popover), find_roomy_side(GTK_WIDGET(popup->field), place.y));
}


void show_words(WordPopup *popup) {
	GtkListBox *list = GTK_LIST_BOX(popup->list);

	/* The user may write in another window by the time the offers come */
	if (!popup->typed || popup->count == 0 || !gtk_widget_has_focus(GTK_WIDGET(popup->field))) {
		gtk_popover_popdown(GTK_POPOVER(popup->popover));
		return;
	}
	if (g_utf8_strlen(popup->typed, -1) >= popup->kind->letters_to_choose)
		gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, 0));
	point_at_word(popup);
	gtk_popover_popup(GTK_POPOVER(popup->popover));
}


void follow_word_text(WordPopup *popup) {
	GtkTextIter start, cursor;

	if (!find_word(popup, &start, &cursor)) {
		hide_words(popup);
		return;
	}
	gtk_text_iter_forward_char(&start);
	g_autofree char *typed = gtk_text_iter_get_text(&start, &cursor);
	if (g_strcmp0(typed, popup->typed) == 0)
		return;
	g_free(popup->typed);
	popup->typed = g_steal_pointer(&typed);
	popup->kind->list(popup, popup->typed, popup->data);
}


gboolean press_word_key(WordPopup *popup, guint key) {
	GtkListBox *list = GTK_LIST_BOX(popup->list);
	GtkListBoxRow *chosen = gtk_list_box_get_selected_row(list), *first = gtk_list_box_get_row_at_index(list, 0);

	if (!gtk_widget_get_visible(popup->popover) || !first)
		return FALSE;
	if (gdk_keyval_to_unicode(key) == popup->kind->mark && g_object_get_data(G_OBJECT(first), "is-whole")) {
		take_word(popup, first);
		return TRUE;
	}
	switch (key) {
	case GDK_KEY_Up:
	case GDK_KEY_Down: {
		/* The first press goes to the first offer, or up to the last one */
		int last = popup->count - 1, step = key == GDK_KEY_Up ? last : 1;
		int from = chosen ? gtk_list_box_row_get_index(chosen) : key == GDK_KEY_Up ? 0 : last;
		gtk_list_box_select_row(list, gtk_list_box_get_row_at_index(list, (from + step) % popup->count));
		return TRUE;
	}
	case GDK_KEY_Return:
	case GDK_KEY_KP_Enter:
		if (!chosen)
			return FALSE;
		take_word(popup, chosen);
		return TRUE;
	case GDK_KEY_Tab:
		take_word(popup, chosen ? chosen : first);
		return TRUE;
	case GDK_KEY_Escape:
		gtk_popover_popdown(GTK_POPOVER(popup->popover));
		return TRUE;
	default:
		return FALSE;
	}
}


WordPopup *create_word_popup(const WordKind *kind, GtkTextView *field, gpointer data) {
	WordPopup *popup = g_new0(WordPopup, 1);

	popup->kind = kind;
	popup->data = data;
	popup->field = field;
	popup->list = gtk_list_box_new();
	g_signal_connect(popup->list, "row-activated", G_CALLBACK(click_word), popup);
	popup->popover = g_object_ref_sink(gtk_popover_new());
	gtk_popover_set_child(GTK_POPOVER(popup->popover), popup->list);
	gtk_popover_set_has_arrow(GTK_POPOVER(popup->popover), FALSE);
	/* The keyboard stays with the text, which goes on narrowing the list */
	gtk_popover_set_autohide(GTK_POPOVER(popup->popover), FALSE);
	gtk_widget_set_halign(popup->popover, GTK_ALIGN_START);
	gtk_widget_set_can_focus(popup->popover, FALSE);
	gtk_widget_add_css_class(popup->popover, "word-popup");
	attach_popover(popup->popover, GTK_WIDGET(field));
	return popup;
}


void free_word_popup(WordPopup *popup) {
	g_object_unref(popup->popover);
	g_free(popup->typed);
	g_free(popup);
}
