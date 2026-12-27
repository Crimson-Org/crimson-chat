#include <string.h>

#include "conversation/labels.h"


GtkWidget *create_label(const char *css_class) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
	gtk_widget_add_css_class(label, css_class);
	return label;
}


GtkWidget *create_centered_label(const char *css_class) {
	GtkWidget *label = create_label(css_class);

	gtk_label_set_xalign(GTK_LABEL(label), 0.5);
	gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
	gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
	return label;
}


gboolean has_endless_word(const char *text) {
	const size_t LONGEST_WORD = 8000;
	size_t length;

	for (; *text; text += length + (text[length] != 0)) {
		length = strcspn(text, " \t\n");
		if (length > LONGEST_WORD)
			return TRUE;
	}
	return FALSE;
}


char *describe_length(gint64 milliseconds) {
	const gint64 SECOND = 1000, MINUTE = 60;
	gint64 seconds = milliseconds / SECOND;

	return g_strdup_printf("%" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT, seconds / MINUTE, seconds % MINUTE);
}
