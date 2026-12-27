#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "conversation/link-card.h"

#define PICTURE_SIZE 64

typedef struct {
	GtkWidget *box, *title, *detail;
} CardPage;

struct LinkCard {
	GtkWidget *button, *pages, *icon, *picture;
	CardPage waiting, ready;
	Session *session;
	MediaCache *media;
	char *link;
	gboolean hides_picture;
};

/* Gives its one child a size that never follows what the child holds. The style sheet makes it higher for larger words */
G_DECLARE_FINAL_TYPE(CardLayout, card_layout, CRIMSON, CARD_LAYOUT, GtkLayoutManager)

struct _CardLayout {
	GtkLayoutManager parent_instance;
};

G_DEFINE_FINAL_TYPE(CardLayout, card_layout, GTK_TYPE_LAYOUT_MANAGER)


static void measure(GtkLayoutManager *manager, GtkWidget *widget, GtkOrientation orientation, int for_size,
	int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
	/* The least fits a bubble in the narrowest window */
	const int LEAST_WIDTH = 224, WIDTH = 320;
	gboolean is_width = orientation == GTK_ORIENTATION_HORIZONTAL;

	*minimum = is_width ? LEAST_WIDTH : PICTURE_SIZE;
	*natural = is_width ? WIDTH : PICTURE_SIZE;
}


static void allocate(GtkLayoutManager *manager, GtkWidget *widget, int width, int height, int baseline) {
	GtkWidget *child = gtk_widget_get_first_child(widget);

	/* GTK asks that a child is measured before it gets its size */
	gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
	gtk_widget_allocate(child, width, height, -1, NULL);
}


static void card_layout_class_init(CardLayoutClass *class) {
	GTK_LAYOUT_MANAGER_CLASS(class)->measure = measure;
	GTK_LAYOUT_MANAGER_CLASS(class)->allocate = allocate;
}


static void card_layout_init(CardLayout *layout) {
}


static GtkWidget *create_line(const char *css_class, int lines) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_label_set_wrap(GTK_LABEL(label), lines > 1);
	gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_lines(GTK_LABEL(label), lines);
	gtk_widget_add_css_class(label, css_class);
	return label;
}


/* The sign is what stands in the place of the picture */
static CardPage create_page(GtkWidget *sign) {
	const int DETAIL_LINES = 2;
	CardPage page = {gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL), create_line("link-title", 1),
		create_line("link-detail", DETAIL_LINES)};
	GtkWidget *place = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	gtk_widget_set_size_request(place, PICTURE_SIZE, PICTURE_SIZE);
	gtk_widget_set_hexpand(place, FALSE);
	gtk_widget_set_overflow(place, GTK_OVERFLOW_HIDDEN);
	gtk_widget_add_css_class(place, "link-picture");
	gtk_widget_set_hexpand(sign, TRUE);
	gtk_box_append(GTK_BOX(place), sign);
	gtk_box_append(GTK_BOX(texts), page.title);
	gtk_box_append(GTK_BOX(texts), page.detail);
	gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
	gtk_widget_set_hexpand(texts, TRUE);
	gtk_box_append(GTK_BOX(page.box), place);
	gtk_box_append(GTK_BOX(page.box), texts);
	return page;
}


static void follow_picture(GtkPicture *picture, GParamSpec *spec, LinkCard *card) {
	gtk_widget_set_visible(card->icon, gtk_picture_get_paintable(picture) == NULL);
}


static GtkWidget *create_picture(LinkCard *card) {
	GtkWidget *frame = gtk_overlay_new();

	card->icon = gtk_image_new_from_icon_name("web-browser-symbolic");
	gtk_image_set_icon_size(GTK_IMAGE(card->icon), GTK_ICON_SIZE_LARGE);
	card->picture = gtk_picture_new();
	gtk_picture_set_content_fit(GTK_PICTURE(card->picture), GTK_CONTENT_FIT_COVER);
	g_signal_connect(card->picture, "notify::paintable", G_CALLBACK(follow_picture), card);
	gtk_overlay_set_child(GTK_OVERLAY(frame), card->icon);
	gtk_overlay_add_overlay(GTK_OVERLAY(frame), card->picture);
	return frame;
}


static void free_card(gpointer data) {
	LinkCard *card = data;

	g_free(card->link);
	g_free(card);
}


LinkCard *create_link_card(Session *session, MediaCache *media) {
	LinkCard *card = g_new0(LinkCard, 1);
	GtkWidget *frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	card->session = session;
	card->media = media;
	card->waiting = create_page(create_loading_spinner());
	card->ready = create_page(create_picture(card));
	card->pages = gtk_stack_new();
	gtk_stack_add_child(GTK_STACK(card->pages), card->waiting.box);
	gtk_stack_add_child(GTK_STACK(card->pages), card->ready.box);
	gtk_stack_set_transition_duration(GTK_STACK(card->pages), FADE_IN_MILLISECONDS);
	gtk_box_append(GTK_BOX(frame), card->pages);
	gtk_widget_set_layout_manager(frame, g_object_new(card_layout_get_type(), NULL));
	gtk_widget_add_css_class(frame, "link-page");
	card->button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(card->button), frame);
	gtk_widget_add_css_class(card->button, "link-card");
	gtk_widget_set_focus_on_click(card->button, FALSE);
	/* The button gets a target before its action, which GTK checks at once */
	gtk_actionable_set_action_target(GTK_ACTIONABLE(card->button), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(card->button), "win.open-link");
	g_object_set_data_full(G_OBJECT(card->button), "link-card", card, free_card);
	return card;
}


GtkWidget *get_link_widget(LinkCard *card) {
	return card->button;
}


static char *name_site(const char *link) {
	g_autoptr(GUri) uri = g_uri_parse(link, G_URI_FLAGS_PARSE_RELAXED, NULL);
	const char *host = uri ? g_uri_get_host(uri) : NULL;

	if (!host)
		return g_strdup(link);
	return g_strdup(g_str_has_prefix(host, "www.") ? host + strlen("www.") : host);
}


/* The site's name and the link stand in for what the page has not said */
static void show_page(LinkCard *card, GtkStackTransitionType transition) {
	const LinkPreview *preview = get_link_preview(card->session, card->link);
	gboolean is_ready = preview && !preview->is_loading;
	CardPage *page = is_ready ? &card->ready : &card->waiting;
	g_autofree char *site = name_site(card->link);

	gtk_label_set_text(GTK_LABEL(page->title), is_ready && preview->title[0] ? preview->title : site);
	gtk_label_set_text(GTK_LABEL(page->detail), is_ready && preview->description[0] ? preview->description : card->link);
	show_cached_media(card->media, card->picture, is_ready && !card->hides_picture ? preview->picture : "");
	gtk_stack_set_transition_type(GTK_STACK(card->pages), transition);
	gtk_stack_set_visible_child(GTK_STACK(card->pages), page->box);
}


void show_link_card(LinkCard *card, CrimsonMessage *message) {
	gtk_widget_set_visible(card->button, message->link[0] != '\0');
	g_set_str(&card->link, message->link);
	card->hides_picture = message->hides_pictures;
	if (!message->link[0])
		return;
	gtk_actionable_set_action_target(GTK_ACTIONABLE(card->button), "s", message->link);
	load_link_preview(card->session, message->link);
	show_page(card, GTK_STACK_TRANSITION_TYPE_NONE);
}


void refresh_link_card(LinkCard *card, const char *link) {
	if (g_strcmp0(card->link, link) == 0)
		show_page(card, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
}
