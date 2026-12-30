#include <adwaita.h>

#include "app/preferences.h"
#include "common/widgets/row-drag.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/room.h"
#include "rooms/space-rail.h"
#include "session/session.h"
#include "widgets/css-class.h"
#include "widgets/menu-popover.h"

#define RAIL_AVATAR_SIZE 48
#define LOOSE_CHATS_ICON "io.github.CrimsonOrg.CrimsonChat-symbolic"
#define LOW_PRIORITY_ICON "crimson-archive-symbolic"

typedef struct {
	GListModel *spaces;
	/* SpaceBadge by space ID, kept by the caller */
	GHashTable *badges;
	GtkWidget *rail, *list;
	/* The picked space, or NULL for the chats in none */
	char *space_id;
	/* Rows that change, or that the app picks, select themselves, which picks nothing */
	gboolean is_filling, is_unpicked;
	gboolean has_low_priority;
	SpaceChosen chosen;
	SpaceMoved moved;
	RoomMenuAsked menu_asked;
	gpointer data;
} SpaceRail;


/* A chat that waits for the user alone, by a mention, a direct message or an invite, counts in the accent color, and
 * other unread chats only show a quiet dot, so the rail never outshouts the chats */
static void show_row_badge(SpaceRail *rail, GtkWidget *row) {
	const gint64 BADGE_MOST = 99;
	const char *space_id = g_object_get_data(G_OBJECT(row), "space-id");
	SpaceBadge *badge = g_hash_table_lookup(rail->badges, space_id ? space_id : "");
	GtkWidget *label = g_object_get_data(G_OBJECT(row), "badge");
	gint64 unread = badge ? badge->unread : 0;
	gboolean is_wanted = badge && badge->is_wanted;
	g_autofree char *text = unread > BADGE_MOST ? g_strdup_printf("%" G_GINT64_FORMAT "+", BADGE_MOST)
		: g_strdup_printf("%" G_GINT64_FORMAT, unread);

	GtkWidget *ring = gtk_widget_get_parent(label);

	gtk_label_set_text(GTK_LABEL(label), text);
	gtk_widget_set_visible(label, is_wanted);
	gtk_widget_set_visible(ring, unread > 0);
	if (is_wanted)
		gtk_widget_remove_css_class(ring, "quiet");
	else
		gtk_widget_add_css_class(ring, "quiet");
}


static gboolean is_low_priority(const char *space_id) {
	return g_strcmp0(space_id, LOW_PRIORITY_LIST) == 0;
}


static GtkWidget *create_row(const char *space_id) {
	const char *icon = !space_id ? LOOSE_CHATS_ICON : is_low_priority(space_id) ? LOW_PRIORITY_ICON : NULL;
	GtkWidget *row = gtk_list_box_row_new();
	GtkWidget *frame = gtk_overlay_new();
	GtkWidget *avatar = adw_avatar_new(RAIL_AVATAR_SIZE, NULL, icon == NULL);
	/* The badge sits on a ring in the rail's color, which parts it from the picture */
	GtkWidget *ring = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *badge = gtk_label_new(NULL);

	if (icon)
		adw_avatar_set_icon_name(ADW_AVATAR(avatar), icon);
	gtk_widget_add_css_class(frame, "rail-picture");
	gtk_widget_set_halign(frame, GTK_ALIGN_CENTER);
	gtk_overlay_set_child(GTK_OVERLAY(frame), avatar);
	gtk_widget_add_css_class(badge, "rail-count");
	gtk_widget_add_css_class(ring, "rail-badge");
	gtk_widget_set_halign(ring, GTK_ALIGN_END);
	gtk_widget_set_valign(ring, GTK_ALIGN_END);
	gtk_widget_set_can_target(ring, FALSE);
	gtk_box_append(GTK_BOX(ring), badge);
	gtk_overlay_add_overlay(GTK_OVERLAY(frame), ring);
	gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), frame);
	g_object_set_data(G_OBJECT(row), "badge", badge);
	g_object_set_data(G_OBJECT(row), "avatar", avatar);
	gtk_widget_add_css_class(row, "rail-row");
	if (is_low_priority(space_id))
		gtk_widget_add_css_class(row, "low-priority");
	g_object_set_data_full(G_OBJECT(row), "space-id", g_strdup(space_id), g_free);
	return row;
}


static GtkWidget *find_row(SpaceRail *rail, const char *space_id) {
	GtkWidget *row = gtk_widget_get_first_child(rail->list);

	while (row && g_strcmp0(g_object_get_data(G_OBJECT(row), "space-id"), space_id) != 0)
		row = gtk_widget_get_next_sibling(row);
	return row;
}


static gboolean is_same_id(gconstpointer id, gconstpointer other) {
	return g_strcmp0(id, other) == 0;
}


static void remove_other_rows(SpaceRail *rail, GPtrArray *ids) {
	GtkWidget *next;

	for (GtkWidget *row = gtk_widget_get_first_child(rail->list); row; row = next) {
		next = gtk_widget_get_next_sibling(row);
		if (!g_ptr_array_find_with_equal_func(ids, g_object_get_data(G_OBJECT(row), "space-id"), is_same_id, NULL))
			gtk_list_box_remove(GTK_LIST_BOX(rail->list), row);
	}
}


/* A row that has its place already stays there, since the user may be pressing it */
static GtkWidget *place_row(SpaceRail *rail, int place, const char *space_id) {
	GtkListBox *list = GTK_LIST_BOX(rail->list);
	GtkWidget *found = find_row(rail, space_id);

	if (found && gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(found)) == place)
		return found;
	g_autoptr(GtkWidget) row = g_object_ref_sink(found ? found : create_row(space_id));
	if (found)
		gtk_list_box_remove(list, row);
	gtk_list_box_insert(list, row, place);
	return row;
}


/* A picture takes its color from these words, so a row that is no space has the same ones in every language */
static const char *find_color_words(const char *space_id) {
	return is_low_priority(space_id) ? "Low Priority Chats" : "Chats";
}


static void show_row(SpaceRail *rail, GtkWidget *row) {
	const char *space_id = g_object_get_data(G_OBJECT(row), "space-id");
	g_autoptr(CrimsonRoom) space = space_id ? find_room(rail->spaces, space_id) : NULL;
	const char *name = space ? space->name : space_id ? TEXT_LOW_PRIORITY_CHATS : TEXT_CHATS;

	if (space)
		show_room_avatar(g_object_get_data(G_OBJECT(row), "avatar"), space);
	else
		show_avatar(g_object_get_data(G_OBJECT(row), "avatar"), NULL, find_color_words(space_id), "");
	gtk_widget_set_tooltip_text(row, name);
	gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
	show_row_badge(rail, row);
}


static GtkWidget *select_picked_row(SpaceRail *rail) {
	GtkWidget *row = rail->is_unpicked ? NULL : find_row(rail, rail->space_id);

	if (row)
		gtk_list_box_select_row(GTK_LIST_BOX(rail->list), GTK_LIST_BOX_ROW(row));
	return row;
}


static void pick_row(GtkListBox *list, GtkListBoxRow *row, SpaceRail *rail) {
	const char *space_id = row ? g_object_get_data(G_OBJECT(row), "space-id") : NULL;

	if (!row || rail->is_filling || (!rail->is_unpicked && g_strcmp0(space_id, rail->space_id) == 0))
		return;
	rail->is_unpicked = FALSE;
	g_set_str(&rail->space_id, space_id);
	rail->chosen(rail->space_id, rail->data);
}


/* A row may go while the menu is open, so it hangs on the rail around them */
static void ask_for_menu(GtkWidget *list, double x, double y, gpointer data) {
	SpaceRail *rail = data;
	GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(list), (int)y);
	const char *space_id = row ? g_object_get_data(G_OBJECT(row), "space-id") : NULL;
	g_autoptr(CrimsonRoom) space = space_id ? find_room(rail->spaces, space_id) : NULL;
	graphene_point_t point;

	if (space && gtk_widget_compute_point(list, rail->rail, &GRAPHENE_POINT_INIT((float)x, (float)y), &point))
		rail->menu_asked(space, rail->rail, point.x, point.y, rail->data);
}


static void insert_id(GPtrArray *ids, int place, const char *id) {
	g_ptr_array_insert(ids, MIN(place, (int)ids->len), g_strdup(id));
}


/* What each row stands for, from the top: a space, the low priority chats, or NULL for the chats in no space */
static GPtrArray *list_row_ids(SpaceRail *rail) {
	const Preferences *preferences = get_preferences();
	/* The upper row goes in first, since it moves the place of the other */
	gboolean is_low_priority_above = preferences->low_priority_place < preferences->chats_place;
	GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
	guint count = g_list_model_get_n_items(rail->spaces);

	for (guint index = 0; index < count; index++) {
		g_autoptr(CrimsonRoom) space = g_list_model_get_item(rail->spaces, index);
		g_ptr_array_add(ids, g_strdup(space->id));
	}
	if (rail->has_low_priority && is_low_priority_above)
		insert_id(ids, preferences->low_priority_place, LOW_PRIORITY_LIST);
	insert_id(ids, preferences->chats_place, NULL);
	if (rail->has_low_priority && !is_low_priority_above)
		insert_id(ids, preferences->low_priority_place, LOW_PRIORITY_LIST);
	return ids;
}


static void fill_rail(SpaceRail *rail) {
	g_autoptr(GPtrArray) ids = list_row_ids(rail);

	rail->is_filling = TRUE;
	remove_other_rows(rail, ids);
	for (guint place = 0; place < ids->len; place++)
		show_row(rail, place_row(rail, (int)place, ids->pdata[place]));
	select_picked_row(rail);
	rail->is_filling = FALSE;
	gtk_widget_set_visible(rail->rail, ids->len > 1);
}


/* The server keeps the order of the spaces, and this computer the places of the other rows among them */
static void move_row(guint from, guint to, gpointer data) {
	SpaceRail *rail = data;
	g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) spaces = g_ptr_array_new();

	for (GtkWidget *row = gtk_widget_get_first_child(rail->list); row; row = gtk_widget_get_next_sibling(row))
		g_ptr_array_add(rows, g_strdup(g_object_get_data(G_OBJECT(row), "space-id")));
	char *moved = g_ptr_array_steal_index(rows, from);
	g_ptr_array_insert(rows, (int)to, moved);
	for (guint place = 0; place < rows->len; place++) {
		char *id = rows->pdata[place];
		if (!id)
			get_preferences()->chats_place = (int)place;
		else if (g_str_equal(id, LOW_PRIORITY_LIST))
			get_preferences()->low_priority_place = (int)place;
		else
			g_ptr_array_add(spaces, id);
	}
	g_ptr_array_add(spaces, NULL);
	save_preferences();
	if (moved && !g_str_equal(moved, LOW_PRIORITY_LIST))
		rail->moved(moved, (const char *const *)spaces->pdata, rail->data);
	fill_rail(rail);
}


static void follow_spaces(GListModel *spaces, guint position, guint removed, guint added, SpaceRail *rail) {
	gboolean is_space = rail->space_id && !g_str_equal(rail->space_id, LOW_PRIORITY_LIST);
	g_autoptr(CrimsonRoom) picked = is_space ? find_room(spaces, rail->space_id) : NULL;

	if (is_space && !picked) {
		g_clear_pointer(&rail->space_id, g_free);
		rail->chosen(NULL, rail->data);
	}
	fill_rail(rail);
}


/* A space out of sight with chats waiting tints the rail's edge on its side, so nothing waits unseen */
static void show_hidden_badges(SpaceRail *rail) {
	GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(rail->rail));
	double top = gtk_adjustment_get_value(scroll);
	double bottom = top + gtk_adjustment_get_page_size(scroll);
	gboolean is_above = FALSE, is_below = FALSE;
	graphene_rect_t bounds;

	for (GtkWidget *row = gtk_widget_get_first_child(rail->list); row; row = gtk_widget_get_next_sibling(row)) {
		GtkWidget *ring = gtk_widget_get_parent(g_object_get_data(G_OBJECT(row), "badge"));
		gboolean waits = gtk_widget_get_visible(ring) && !gtk_widget_has_css_class(ring, "quiet");
		if (!waits || !gtk_widget_compute_bounds(row, rail->list, &bounds))
			continue;
		is_above |= bounds.origin.y < top;
		is_below |= bounds.origin.y + bounds.size.height > bottom;
	}
	set_css_class(rail->rail, "waits-above", is_above);
	set_css_class(rail->rail, "waits-below", is_below);
}


static void follow_rail_scroll(GtkAdjustment *scroll, SpaceRail *rail) {
	show_hidden_badges(rail);
}


static void free_space_rail(gpointer data) {
	SpaceRail *rail = data;

	g_signal_handlers_disconnect_by_data(rail->spaces, rail);
	g_object_unref(rail->spaces);
	g_free(rail->space_id);
	g_free(rail);
}


GtkWidget *create_space_rail(GListModel *spaces, GHashTable *badges, SpaceChosen chosen, SpaceMoved moved,
	RoomMenuAsked menu_asked, gpointer data) {
	SpaceRail *rail = g_new0(SpaceRail, 1);

	rail->spaces = g_object_ref(spaces);
	rail->badges = badges;
	rail->chosen = chosen;
	rail->moved = moved;
	rail->menu_asked = menu_asked;
	rail->data = data;
	rail->list = gtk_list_box_new();
	gtk_widget_add_css_class(rail->list, "rail-list");
	g_signal_connect(rail->list, "row-selected", G_CALLBACK(pick_row), rail);
	allow_row_drag(GTK_LIST_BOX(rail->list), move_row, rail);
	follow_menu_presses(rail->list, ask_for_menu, rail);
	rail->rail = gtk_scrolled_window_new();
	/* A scrollbar would lie over the pictures of so narrow a rail, which still scrolls */
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(rail->rail), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(rail->rail), rail->list);
	gtk_widget_add_css_class(rail->rail, "rail");
	g_signal_connect(spaces, "items-changed", G_CALLBACK(follow_spaces), rail);
	GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(rail->rail));
	g_signal_connect(scroll, "value-changed", G_CALLBACK(follow_rail_scroll), rail);
	g_signal_connect(scroll, "changed", G_CALLBACK(follow_rail_scroll), rail);
	fill_rail(rail);
	g_object_set_data_full(G_OBJECT(rail->rail), "space-rail", rail, free_space_rail);
	return rail->rail;
}


void show_low_priority_row(GtkWidget *widget, gboolean is_shown) {
	SpaceRail *rail = g_object_get_data(G_OBJECT(widget), "space-rail");

	if (rail->has_low_priority == is_shown)
		return;
	rail->has_low_priority = is_shown;
	fill_rail(rail);
}


/* The picked row scrolls into sight, since the app may pick a space further down for a chat it opens */
void pick_space(GtkWidget *widget, const char *space_id) {
	SpaceRail *rail = g_object_get_data(G_OBJECT(widget), "space-rail");
	GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(rail->rail));
	graphene_rect_t bounds;

	if (!rail->is_unpicked && g_strcmp0(space_id, rail->space_id) == 0)
		return;
	rail->is_unpicked = FALSE;
	g_set_str(&rail->space_id, space_id);
	rail->is_filling = TRUE;
	GtkWidget *row = select_picked_row(rail);
	rail->is_filling = FALSE;
	if (row && gtk_widget_compute_bounds(row, rail->list, &bounds))
		gtk_adjustment_clamp_page(scroll, bounds.origin.y, bounds.origin.y + bounds.size.height);
}


void unpick_space(GtkWidget *widget) {
	SpaceRail *rail = g_object_get_data(G_OBJECT(widget), "space-rail");

	rail->is_unpicked = TRUE;
	gtk_list_box_unselect_all(GTK_LIST_BOX(rail->list));
}


void show_space_badges(GtkWidget *widget) {
	SpaceRail *rail = g_object_get_data(G_OBJECT(widget), "space-rail");

	for (GtkWidget *row = gtk_widget_get_first_child(rail->list); row; row = gtk_widget_get_next_sibling(row))
		show_row_badge(rail, row);
	show_hidden_badges(rail);
}
