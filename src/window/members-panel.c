#include "lang/en.h"
#include "window/member-view.h"
#include "window/members-panel.h"

struct MembersPanel {
	MemberList *list;
	GSimpleAction *action;
	GtkWidget *split, *view;
	/* The open room, or NULL */
	char *room_id;
	gboolean fits;
};


gboolean wants_members(MembersPanel *panel) {
	g_autoptr(GVariant) state = g_action_get_state(G_ACTION(panel->action));

	return g_variant_get_boolean(state);
}


static gboolean shows_members(MembersPanel *panel) {
	return panel->room_id && panel->fits && wants_members(panel);
}


static void follow_room(MembersPanel *panel) {
	if (g_strcmp0(panel->list->room_id, panel->room_id) == 0)
		return;
	load_members(panel->list, panel->room_id);
	scroll_members_to_top(panel->view);
}


/* The window comes back from the tray */
static void return_to_members(GtkWidget *view, MembersPanel *panel) {
	if (shows_members(panel))
		follow_room(panel);
}


/* The list stays as it is while the panel slides out, and nobody has to keep it up to date while it is out of sight */
static void leave_members(GtkWidget *view, MembersPanel *panel) {
	load_members(panel->list, NULL);
}


static void place_panel(MembersPanel *panel) {
	gboolean is_shown = shows_members(panel);

	g_simple_action_set_enabled(panel->action, panel->room_id && panel->fits);
	if (is_shown && gtk_widget_get_mapped(panel->split))
		follow_room(panel);
	adw_overlay_split_view_set_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(panel->split), is_shown);
}


/* A dialog covers the chat, so the shortcut waits while one is open */
static void change_wish(GSimpleAction *action, GVariant *wants, MembersPanel *panel) {
	if (adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(gtk_widget_get_root(panel->split))))
		return;
	g_simple_action_set_state(action, wants);
	place_panel(panel);
}


void show_members_of(MembersPanel *panel, const char *room_id) {
	g_set_str(&panel->room_id, room_id);
	place_panel(panel);
}


void set_members_fit(MembersPanel *panel, gboolean fits) {
	panel->fits = fits;
	place_panel(panel);
}


GtkWidget *get_members_split(MembersPanel *panel) {
	return panel->split;
}


GtkWidget *create_members_button(MembersPanel *panel) {
	GtkWidget *button = gtk_toggle_button_new();

	gtk_button_set_icon_name(GTK_BUTTON(button), "system-users-symbolic");
	gtk_widget_set_tooltip_text(button, TEXT_MEMBERS_TITLE);
	/* The keyboard stays with the message being written */
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.show-members");
	g_object_bind_property(panel->action, "enabled", button, "visible", G_BINDING_SYNC_CREATE);
	return button;
}


static void open_member(GtkWidget *list, CrimsonRoom *member, gpointer data) {
	gtk_widget_activate_action(list, "win.show-person", "(sss)", member->id, member->name, member->avatar);
}


MembersPanel *create_members_panel(Session *session, GActionMap *actions, GtkWidget *chat, gboolean wants_members) {
	static const PeopleKind KIND = {.open = open_member, .has_groups = TRUE, .is_sidebar = TRUE};
	const int WIDTH = 260;
	MembersPanel *panel = g_new0(MembersPanel, 1);
	AdwOverlaySplitView *split = ADW_OVERLAY_SPLIT_VIEW(adw_overlay_split_view_new());

	panel->list = create_member_list(session);
	panel->split = GTK_WIDGET(split);
	panel->view = create_member_view(panel->list, &KIND, panel);
	panel->action = g_simple_action_new_stateful("show-members", NULL, g_variant_new_boolean(wants_members));
	g_signal_connect(panel->action, "change-state", G_CALLBACK(change_wish), panel);
	g_action_map_add_action(actions, G_ACTION(panel->action));
	gtk_widget_add_css_class(panel->view, "members-panel");
	g_signal_connect(panel->view, "map", G_CALLBACK(return_to_members), panel);
	g_signal_connect(panel->view, "unmap", G_CALLBACK(leave_members), panel);
	adw_overlay_split_view_set_sidebar_position(split, GTK_PACK_END);
	adw_overlay_split_view_set_min_sidebar_width(split, WIDTH);
	adw_overlay_split_view_set_max_sidebar_width(split, WIDTH);
	adw_overlay_split_view_set_show_sidebar(split, FALSE);
	/* Only the button and its key open it, since a swipe would do so in a direct chat too */
	adw_overlay_split_view_set_enable_show_gesture(split, FALSE);
	adw_overlay_split_view_set_enable_hide_gesture(split, FALSE);
	adw_overlay_split_view_set_content(split, chat);
	adw_overlay_split_view_set_sidebar(split, panel->view);
	return panel;
}
