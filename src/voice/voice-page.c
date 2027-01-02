#include "common/widgets/spacing.h"
#include "voice/voice-page.h"


AdwNavigationPage *create_voice_page(const char *title, GtkWidget *button, GtkWidget *content, GtkWidget *bottom) {
	GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new();
	GtkWidget *name = adw_window_title_new(title, "");
	AdwNavigationPage *page = adw_navigation_page_new(view, title);

	gtk_widget_add_css_class(header, "title-bar");
	adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), name);
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
	if (button)
		adw_header_bar_pack_start(ADW_HEADER_BAR(header), button);
	if (bottom) {
		gtk_widget_set_halign(bottom, GTK_ALIGN_CENTER);
		gtk_widget_set_margin_top(bottom, SPACING_NORMAL);
		gtk_widget_set_margin_bottom(bottom, SPACING_LARGE);
		adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(view), bottom);
	}
	g_object_set_data(G_OBJECT(page), "name", name);
	return page;
}


AdwWindowTitle *find_voice_title(AdwNavigationPage *page) {
	return g_object_get_data(G_OBJECT(page), "name");
}
