#include "common/widgets/spacing.h"
#include "emoji/emoji-list.h"
#include "lang/en.h"
#include "wall/chat-wall.h"
#include "wall/tinted.h"
#include "window/wall-sample.h"


static GtkWidget *create_sample_text(const char *text) {
	GtkWidget *label = gtk_label_new(text);

	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_widget_add_css_class(label, "message-text");
	return label;
}


static void add_sample(GtkWidget *box, GtkWidget *sample, const char *css_class, GtkAlign side) {
	gtk_widget_set_halign(sample, side);
	gtk_widget_add_css_class(sample, css_class);
	gtk_box_append(GTK_BOX(box), sample);
}


static GtkWidget *add_own_sample(GtkWidget *box, const char *text) {
	GtkWidget *label = create_sample_text(text), *bubble = create_tinted(label, TINT_BEHIND);

	show_tint(CRIMSON_TINTED(bubble), TRUE);
	gtk_widget_add_css_class(bubble, "own");
	add_sample(box, bubble, "message-bubble", GTK_ALIGN_END);
	return label;
}


void show_sample_emoji(GtkWidget *sample) {
	const Emoji *emoji = get_emoji("👍");
	g_autofree char *text = g_strdup_printf("%s %s", TEXT_WALL_SAMPLE_ANSWER, emoji ? get_toned_emoji(emoji)->text : "");

	gtk_label_set_text(g_object_get_data(G_OBJECT(sample), "answer"), text);
}


GtkWidget *create_wall_sample(void) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT);

	gtk_widget_add_css_class(box, "wall-sample");
	add_sample(box, create_sample_text(TEXT_TODAY), "message-day", GTK_ALIGN_CENTER);
	add_own_sample(box, TEXT_WALL_SAMPLE_START);
	add_sample(box, create_sample_text(TEXT_WALL_SAMPLE), "message-bubble", GTK_ALIGN_START);
	GtkWidget *answer = add_own_sample(box, TEXT_WALL_SAMPLE_ANSWER), *sample = create_chat_wall(box);
	g_object_set_data(G_OBJECT(sample), "answer", answer);
	show_sample_emoji(sample);
	return sample;
}


void add_wall_sample(AdwPreferencesGroup *group, GtkWidget *sample) {
	GtkWidget *row = adw_preferences_row_new();

	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
	gtk_widget_set_focusable(row, FALSE);
	gtk_widget_add_css_class(row, "wall-row");
	/* The wall ends where the corners of the list are rounded */
	gtk_widget_set_overflow(row, GTK_OVERFLOW_HIDDEN);
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), sample);
	adw_preferences_group_add(group, row);
}
