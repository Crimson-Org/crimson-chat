#include <adwaita.h>

#include "app/preferences.h"
#include "common/widgets/spacing.h"
#include "emoji/emoji-page.h"
#include "emoji/emoji-panel.h"
#include "emoji/gif-page.h"
#include "emoji/sticker-page.h"
#include "lang/en.h"
#include "session/engine.h"

typedef struct {
	GtkWidget *popover, *field;
	const EmojiPanelEvents *events;
	gpointer data;
} EmojiPanel;


static void pick_emoji(TileGrid *grid, const char *emoji, gboolean is_click, gpointer data) {
	EmojiPanel *panel = data;

	panel->events->emoji_picked(panel->popover, emoji, panel->data);
	if (is_click && panel->field)
		leave_keyboard_to(grid, panel->field);
}


static void close_with(EmojiPanel *panel, const char *code, void (*send)(const char *code, gpointer data)) {
	g_autofree char *picked = g_strdup(code);

	gtk_popover_popdown(GTK_POPOVER(panel->popover));
	send(picked, panel->data);
}


static void pick_sticker(TileGrid *grid, const char *code, gboolean is_click, gpointer data) {
	EmojiPanel *panel = data;

	close_with(panel, code, panel->events->sticker_picked);
}


static void pick_gif(TileGrid *grid, const char *code, gboolean is_click, gpointer data) {
	EmojiPanel *panel = data;

	close_with(panel, code, panel->events->gif_picked);
}


/* An open popover gets every key itself, also when the field outside of it has the keyboard */
static gboolean write_key(GtkEventControllerKey *keys, guint key, guint code, GdkModifierType state, EmojiPanel *panel) {
	if (key == GDK_KEY_Escape || !gtk_widget_is_focus(panel->field))
		return GDK_EVENT_PROPAGATE;
	return gtk_event_controller_key_forward(keys, panel->field);
}


static void pass_keys_on(EmojiPanel *panel) {
	GtkEventController *keys = gtk_event_controller_key_new();

	/* Before the popover, which uses the arrow keys and Enter */
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	g_signal_connect(keys, "key-pressed", G_CALLBACK(write_key), panel);
	gtk_widget_add_controller(panel->popover, keys);
}


static void follow_gif_choice(GtkWidget *popover, AdwViewStackPage *gifs) {
	adw_view_stack_page_set_visible(gifs, gifs_are_offered() && get_preferences()->shows_gifs);
}


static GtkWidget *create_tabs(EmojiPanel *panel, GtkWidget *emoji, GtkWidget *stickers, GtkWidget *gifs) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_SMALL);
	GtkWidget *stack = adw_view_stack_new(), *switcher = adw_inline_view_switcher_new();

	adw_view_stack_add_titled(ADW_VIEW_STACK(stack), emoji, "emoji", TEXT_EMOJI);
	adw_view_stack_add_titled(ADW_VIEW_STACK(stack), stickers, "stickers", TEXT_STICKERS);
	AdwViewStackPage *gif_tab = adw_view_stack_add_titled(ADW_VIEW_STACK(stack), gifs, "gifs", TEXT_GIFS);
	follow_gif_choice(panel->popover, gif_tab);
	g_signal_connect(panel->popover, "show", G_CALLBACK(follow_gif_choice), gif_tab);
	adw_view_stack_set_enable_transitions(ADW_VIEW_STACK(stack), TRUE);
	adw_inline_view_switcher_set_stack(ADW_INLINE_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(stack));
	gtk_box_append(GTK_BOX(box), switcher);
	gtk_box_append(GTK_BOX(box), stack);
	return box;
}


GtkWidget *create_emoji_panel(Session *session, MediaCache *media, const char *room_id, GtkWidget *field,
	const EmojiPanelEvents *events, gpointer data) {
	EmojiPanel *panel = g_new0(EmojiPanel, 1);
	GtkWidget *emoji = create_emoji_page(session, media, room_id, pick_emoji, panel);

	*panel = (EmojiPanel){gtk_popover_new(), field, events, data};
	gtk_widget_add_css_class(panel->popover, "emoji-panel");
	gtk_popover_set_child(GTK_POPOVER(panel->popover), events->sticker_picked
		? create_tabs(panel, emoji, create_sticker_page(session, media, pick_sticker, panel),
			create_gif_page(session, media, pick_gif, panel)) : emoji);
	if (field)
		pass_keys_on(panel);
	g_object_set_data_full(G_OBJECT(panel->popover), "emoji-panel", panel, g_free);
	return panel->popover;
}


void place_emoji_panel(GtkWidget *panel, GtkWidget *widget, const GdkRectangle *pointed) {
	/* The popover's own padding and arrow, and a gap */
	const int EDGE = 16;
	GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(widget)), *content = gtk_popover_get_child(GTK_POPOVER(panel));
	int width, height, window_width = gtk_widget_get_width(window), window_height = gtk_widget_get_height(window);
	graphene_point_t top;

	if (!gtk_widget_compute_point(widget, window,
		&GRAPHENE_POINT_INIT((float)pointed->x + (float)pointed->width / 2, (float)pointed->y), &top))
		return;
	gtk_widget_measure(content, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL);
	gtk_widget_measure(content, GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL);
	int middle = (int)top.x, half = MIN(width / 2 + EDGE, window_width / 2);
	int excess = MAX((int)top.y + pointed->height + height + 2 * EDGE - window_height, 0);
	gboolean is_above = excess > 0 && top.y >= (float)(height + 2 * EDGE);
	int up = is_above ? 0 : excess;
	gtk_popover_set_position(GTK_POPOVER(panel), is_above ? GTK_POS_TOP : GTK_POS_BOTTOM);
	gtk_popover_set_has_arrow(GTK_POPOVER(panel), up == 0);
	gtk_popover_set_offset(GTK_POPOVER(panel), CLAMP(middle, half, window_width - half) - middle, -up);
}
