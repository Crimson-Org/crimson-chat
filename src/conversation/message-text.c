#include "conversation/code-box.h"
#include "conversation/labels.h"
#include "conversation/message-meta.h"
#include "conversation/message-table.h"
#include "conversation/message-text.h"
#include "conversation/meta-layout.h"
#include "conversation/pictured-label.h"
#include "lang/en.h"
#include "widgets/copied-text.h"
#include "widgets/css-class.h"
#include "widgets/marked-label.h"
#include "widgets/side-scroller.h"

/* How the user left the text of a message */
typedef struct {
	gboolean is_revealed;
	/* A GtkAdjustment with how far each table is scrolled */
	GPtrArray *table_places;
} TextState;

struct MessageText {
	/* NULL for a text without its time */
	Session *session;
	/* Whether covers lie over some of the words, which could be read by selecting them */
	gboolean is_covered;
	/* The last label stands in a frame with its pictures */
	GtkWidget *frame, *blocks, *last, *last_frame, *meta;
	MediaCache *media;
	CrimsonMessage *message;
	GHashTable *states;
};


static void show_blocks(MessageText *text, CrimsonMessage *message, GVariant *blocks);


static void free_state(gpointer data) {
	TextState *state = data;

	g_ptr_array_unref(state->table_places);
	g_free(state);
}


GHashTable *create_text_states(void) {
	return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_state);
}


static TextState *keep_state(MessageText *text) {
	TextState *state = g_hash_table_lookup(text->states, text->message->id);

	if (!state) {
		state = g_new0(TextState, 1);
		state->table_places = g_ptr_array_new_with_free_func(g_object_unref);
		g_hash_table_insert(text->states, g_strdup(text->message->id), state);
	}
	return state;
}


/* A click on a spoiler shows what the message hides, one on code copies it, and any other link opens through the window,
 * which asks first */
static gboolean follow_text_link(GtkLabel *label, const char *address, MessageText *text) {
	if (g_str_has_prefix(address, "spoiler:")) {
		/* The label goes with the hidden words, while GTK still reads it after the click */
		g_idle_add_once(g_object_unref, g_object_ref(label));
		keep_state(text)->is_revealed = TRUE;
		show_blocks(text, text->message, text->message->revealed_blocks);
		/* GTK keeps the hand of the link that is gone until this */
		gtk_label_set_selectable(label, TRUE);
	} else if (g_str_has_prefix(address, "copy:")) {
		copy_with_toast(GTK_WIDGET(label), address + strlen("copy:"));
	} else {
		gtk_widget_activate_action(GTK_WIDGET(label), "win.open-link", "s", address);
	}
	return GDK_EVENT_STOP;
}


static GtkWidget *create_text_label(MessageText *text, const char *css_class) {
	GtkWidget *label = create_label(css_class);

	g_signal_connect(label, "activate-link", G_CALLBACK(follow_text_link), text);
	return label;
}


static void show_last_text(MessageText *text, CrimsonMessage *message, const char *markup, GVariant *pictures) {
	/* A message without words has no line here when its time shows further down */
	gboolean is_emoji = is_bare_emoji(message), shows_meta = text->meta && (is_emoji || !has_line_below_text(message));

	gtk_widget_set_visible(text->last_frame, shows_meta || *markup);
	if (text->meta) {
		gtk_widget_set_visible(text->meta, shows_meta);
		show_message_meta(text->meta, text->session, message);
		lay_meta_over(text->frame, is_emoji);
		set_css_class(text->frame, "with-meta-over", is_emoji);
	}
	gtk_label_set_selectable(GTK_LABEL(text->last), !text->is_covered && !message->is_single_emoji);
	show_pictured_markup(text->last_frame, markup, pictures, text->media);
	align_pictures(text->last_frame, !is_emoji ? 0.5 : message->is_own ? 1 : 0);
	set_css_class(text->last, "emoji-only", message->is_emoji_only);
	set_css_class(text->last, "pictured", pictures && g_variant_n_children(pictures) > 0);
}


static void name_spoiler(GtkWidget *label, gpointer data) {
	name_covered_label(GTK_LABEL(label), _(TEXT_SPOILER));
}


/* A frame from create_pictured_label */
static GtkWidget *create_block(MessageText *text, const char *css_class, const char *markup, GVariant *pictures) {
	GtkWidget *label = create_text_label(text, css_class);
	GtkWidget *frame = create_pictured_label(label);

	gtk_label_set_selectable(GTK_LABEL(label), !text->is_covered);
	show_pictured_markup(frame, markup, pictures, text->media);
	if (text->is_covered)
		g_signal_connect(label, "map", G_CALLBACK(name_spoiler), NULL);
	return frame;
}


static GtkWidget *create_quote(MessageText *text, const char *markup, GVariant *pictures) {
	GtkWidget *quote = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	gtk_widget_add_css_class(quote, "message-reply");
	gtk_widget_add_css_class(quote, "message-quote");
	gtk_box_append(GTK_BOX(quote), create_block(text, "message-reply-text", markup, pictures));
	return quote;
}


static GtkWidget *create_code(MessageText *text, const char *markup, const char *language) {
	GtkWidget *frame = create_block(text, "message-code", markup, NULL);

	return create_code_box(frame, GTK_LABEL(gtk_widget_get_first_child(frame)), language);
}


static gboolean read_cell(GVariant *block, CellPlace *place) {
	gint64 row, column;

	if (!g_variant_lookup(block, "row", "x", &row) || !g_variant_lookup(block, "column", "x", &column))
		return FALSE;
	*place = (CellPlace){.row = (int)row, .column = (int)column};
	g_variant_lookup(block, "is-heading", "b", &place->is_heading);
	return TRUE;
}


static void insert_block(MessageText *text, GtkWidget *block) {
	gtk_box_insert_child_after(GTK_BOX(text->blocks), block, gtk_widget_get_prev_sibling(text->last_frame));
}


static CrimsonMessageTable *insert_table(MessageText *text, guint number) {
	GtkWidget *table = create_message_table(), *scroller;
	GPtrArray *places = keep_state(text)->table_places;

	if (number == places->len)
		g_ptr_array_add(places, g_object_ref_sink(gtk_adjustment_new(0, 0, 0, 0, 0, 0)));
	scroller = create_side_scroller(table, places->pdata[number]);
	gtk_widget_add_css_class(scroller, "message-table-scroller");
	gtk_widget_set_halign(scroller, GTK_ALIGN_START);
	insert_block(text, scroller);
	return CRIMSON_MESSAGE_TABLE(table);
}


static void show_blocks(MessageText *text, CrimsonMessage *message, GVariant *blocks) {
	/* The one that the cells go to */
	CrimsonMessageTable *table = NULL;
	guint tables = 0;
	gsize count = g_variant_n_children(blocks);
	g_autofree char *last_markup = g_strdup("");
	g_autoptr(GVariant) last_pictures = NULL;

	text->is_covered = blocks != message->revealed_blocks && g_variant_n_children(message->revealed_blocks) > 0;
	for (GtkWidget *child; (child = gtk_widget_get_first_child(text->blocks)) != text->last_frame;)
		gtk_box_remove(GTK_BOX(text->blocks), child);
	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(blocks, index);
		g_autoptr(GVariant) block = g_variant_get_variant(boxed);
		g_autoptr(GVariant) pictures = g_variant_lookup_value(block, "pictures", G_VARIANT_TYPE("av"));
		const char *markup = "", *language;
		gboolean is_quote = FALSE;
		CellPlace place;

		g_variant_lookup(block, "markup", "&s", &markup);
		g_variant_lookup(block, "is-quote", "b", &is_quote);
		if (read_cell(block, &place)) {
			if (place.row == 0 && place.column == 0)
				table = insert_table(text, tables++);
			add_table_cell(table, create_block(text, "message-text", markup, pictures), place);
		} else if (g_variant_lookup(block, "language", "&s", &language)) {
			insert_block(text, create_code(text, markup, language));
		} else if (is_quote) {
			insert_block(text, create_quote(text, markup, pictures));
		} else if (index == count - 1) {
			g_free(last_markup);
			last_markup = g_strdup(markup);
			last_pictures = g_steal_pointer(&pictures);
		} else {
			insert_block(text, create_block(text, "message-text", markup, pictures));
		}
	}
	show_last_text(text, message, last_markup, last_pictures);
}


void show_message_text(MessageText *text, CrimsonMessage *message) {
	TextState *state = g_hash_table_lookup(text->states, message->id);
	gboolean is_revealed = state && state->is_revealed && g_variant_n_children(message->revealed_blocks) > 0;

	g_set_object(&text->message, message);
	show_blocks(text, message, is_revealed ? message->revealed_blocks : message->blocks);
	gtk_accessible_update_property(GTK_ACCESSIBLE(text->last), GTK_ACCESSIBLE_PROPERTY_LABEL, message->text, -1);
}


GtkWidget *get_text_widget(MessageText *text) {
	return text->frame;
}


static void free_message_text(gpointer data) {
	MessageText *text = data;

	g_clear_object(&text->message);
	g_hash_table_unref(text->states);
	g_free(text);
}


MessageText *create_message_text(Session *session, MediaCache *media, GHashTable *states) {
	MessageText *text = g_new0(MessageText, 1);

	text->session = session;
	text->media = media;
	text->states = states ? g_hash_table_ref(states) : create_text_states();
	text->last = create_text_label(text, "message-text");
	text->last_frame = create_pictured_label(text->last);
	text->blocks = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append(GTK_BOX(text->blocks), text->last_frame);
	text->frame = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(text->frame), text->blocks);
	if (session) {
		text->meta = create_message_meta(session);
		gtk_widget_set_layout_manager(text->frame, create_meta_layout(GTK_LABEL(text->last)));
		gtk_box_append(GTK_BOX(text->frame), text->meta);
	}
	g_object_set_data_full(G_OBJECT(text->frame), "text", text, free_message_text);
	return text;
}
