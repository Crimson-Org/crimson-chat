#include "widgets/still-page.h"


GtkWidget *add_still_page(GtkWidget *stack) {
	GtkWidget *page = gtk_picture_new();

	/* Never stretched, since the members beside the chat slide in or out at the same time and change its width */
	gtk_picture_set_content_fit(GTK_PICTURE(page), GTK_CONTENT_FIT_COVER);
	gtk_stack_add_child(GTK_STACK(stack), page);
	return page;
}


void hold_still(GtkWidget *stack, GtkWidget *still_page) {
	GtkStack *pages = GTK_STACK(stack);
	GtkWidget *shown = gtk_stack_get_visible_child(pages);
	GtkAlign place = gtk_widget_get_halign(shown);
	g_autoptr(GdkPaintable) page = gtk_widget_paintable_new(shown);
	g_autoptr(GdkPaintable) still = gdk_paintable_get_current_image(page);

	gtk_widget_set_halign(still_page, place == GTK_ALIGN_FILL ? GTK_ALIGN_START : place);
	gtk_widget_set_valign(still_page, gtk_widget_get_valign(shown));
	gtk_picture_set_paintable(GTK_PICTURE(still_page), still);
	gtk_stack_set_transition_type(pages, GTK_STACK_TRANSITION_TYPE_NONE);
	gtk_stack_set_visible_child(pages, still_page);
}
