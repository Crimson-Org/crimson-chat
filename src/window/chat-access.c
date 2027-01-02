#include "lang/en.h"
#include "rooms/asked-room.h"
#include "widgets/copied-text.h"
#include "widgets/questions.h"
#include "widgets/saved-entry.h"
#include "widgets/setting-rows.h"
#include "window/chat-access.h"

struct AccessEditor {
	Session *session;
	char *room_id;
	gboolean is_space;
	GtkWidget *view, *entry, *history_group, *history, *address, *server, *copy_address, *listed, *right_group;
	/* What nobody can take back */
	GtkWidget *final_group, *encrypt, *upgrade;
	/* A row for each right of any chat, which knows the name of its right */
	GPtrArray *rights;
	/* The rows follow the engine rather than the user, so they ask for nothing */
	gboolean is_showing;
	gboolean is_upgrading;
	/* The saved address, and whether another is on its way to the server */
	char *shown_address;
	gboolean is_saving_address;
};


static void free_editor(gpointer data) {
	AccessEditor *editor = data;

	g_free(editor->room_id);
	g_free(editor->shown_address);
	g_ptr_array_unref(editor->rights);
	g_free(editor);
}


/* Whether the user made the choice, which then stays in its row until the server has it or refuses it. News of the
 * other choices comes in meanwhile, and may move a named choice, which is therefore told by its quark */
static gboolean take_choice(AccessEditor *editor, gpointer row, guint choice) {
	if (editor->is_showing)
		return FALSE;
	g_object_set_data(row, "sent", GUINT_TO_POINTER(choice + 1));
	return TRUE;
}


static gboolean is_on_its_way(GtkWidget *row, guint current, gboolean is_refused) {
	guint sent = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "sent"));

	if (sent != 0 && sent != current + 1 && !is_refused)
		return TRUE;
	g_object_set_data(G_OBJECT(row), "sent", NULL);
	return FALSE;
}


/* What the user chose in a row of show_choices, or NULL when the row only follows the engine */
static const char *take_named_choice(AccessEditor *editor, AdwComboRow *row) {
	char **choices = g_object_get_data(G_OBJECT(row), "choices");
	guint choice = adw_combo_row_get_selected(row);

	return take_choice(editor, row, g_quark_from_string(choices[choice])) ? choices[choice] : NULL;
}


static void follow_entry(AdwComboRow *row, GParamSpec *spec, AccessEditor *editor) {
	const char *entry = take_named_choice(editor, row);

	if (entry)
		set_entry(editor->session, editor->room_id, entry);
}


static void follow_history(AdwComboRow *row, GParamSpec *spec, AccessEditor *editor) {
	const char *history = take_named_choice(editor, row);

	if (history)
		set_history(editor->session, editor->room_id, history);
}


static void apply_address(AdwEntryRow *row, AccessEditor *editor) {
	editor->is_saving_address = TRUE;
	set_address(editor->session, editor->room_id, gtk_editable_get_text(GTK_EDITABLE(row)));
}


/* The server beside the name starts with its colon */
static void click_copy_address(GtkButton *button, AccessEditor *editor) {
	g_autofree char *address = g_strdup_printf("#%s%s", editor->shown_address,
		gtk_label_get_text(GTK_LABEL(editor->server)));

	copy_with_toast(GTK_WIDGET(button), address);
}


static void follow_listed(AdwSwitchRow *row, GParamSpec *spec, AccessEditor *editor) {
	gboolean is_listed = adw_switch_row_get_active(row);

	if (take_choice(editor, row, is_listed))
		set_listed(editor->session, editor->room_id, is_listed);
}


static void follow_right(AdwComboRow *row, GParamSpec *spec, AccessEditor *editor) {
	guint role = adw_combo_row_get_selected(row);

	if (take_choice(editor, row, role))
		set_right(editor->session, editor->room_id, g_object_get_data(G_OBJECT(row), "right"), role);
}


static void ask_about_room(AccessEditor *editor, const Question *question, QuestionAccepted accepted) {
	ask_question(editor->view, question, accepted, create_asked_room(editor->session, editor->room_id), free_asked_room);
}


static void do_encrypt(const char *text, gpointer data) {
	AskedRoom *asked = data;

	encrypt_room(asked->session, asked->room_id);
}


static void click_encrypt(AdwButtonRow *row, AccessEditor *editor) {
	ask_about_room(editor, &(Question){.title = TEXT_ENCRYPT_TITLE, .description = TEXT_ENCRYPT_DESCRIPTION,
		.accept = TEXT_ENCRYPT_ACCEPT}, do_encrypt);
}


static void do_upgrade(const char *text, gpointer data) {
	AskedRoom *asked = data;

	upgrade_room(asked->session, asked->room_id);
}


static void click_upgrade(AdwButtonRow *row, AccessEditor *editor) {
	gboolean is_open = g_strcmp0(editor->session->access.entry, "anyone") == 0;

	ask_about_room(editor, &(Question){.title = TEXT_UPGRADE_TITLE,
		.description = is_open ? TEXT_UPGRADE_JOINS : TEXT_UPGRADE_INVITES, .accept = TEXT_UPGRADE_ACCEPT}, do_upgrade);
}


static char *describe_entry(const char *entry, const ChatAccess *access) {
	if (g_str_equal(entry, "anyone"))
		return g_strdup(TEXT_ENTRY_ANYONE);
	if (g_str_equal(entry, "asking"))
		return g_strdup(TEXT_ENTRY_ASKING);
	if (g_str_equal(entry, "space"))
		return access->space[0] ? g_strdup_printf(TEXT_ENTRY_SPACE, access->space) : g_strdup(TEXT_ENTRY_ITS_SPACE);
	return g_strdup(TEXT_ENTRY_INVITED);
}


static char *describe_history(const char *history, const ChatAccess *access) {
	if (g_str_equal(history, "open"))
		return g_strdup(TEXT_HISTORY_OPEN);
	if (g_str_equal(history, "since-invite"))
		return g_strdup(TEXT_HISTORY_SINCE_INVITE);
	if (g_str_equal(history, "since-join"))
		return g_strdup(TEXT_HISTORY_SINCE_JOIN);
	return g_strdup(TEXT_HISTORY_ALL);
}


static void show_choices(GtkWidget *row, char **choices, const char *chosen,
	char *(*describe)(const char *choice, const ChatAccess *access), const ChatAccess *access) {
	g_autoptr(GtkStringList) texts = gtk_string_list_new(NULL);
	guint selected = 0;

	for (guint index = 0; choices[index]; index++) {
		gtk_string_list_take(texts, describe(choices[index], access));
		if (g_str_equal(choices[index], chosen))
			selected = index;
	}
	if (is_on_its_way(row, g_quark_from_string(chosen), access->is_refused))
		return;
	g_object_set_data_full(G_OBJECT(row), "choices", g_strdupv(choices), (GDestroyNotify)g_strfreev);
	adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(texts));
	adw_combo_row_set_selected(ADW_COMBO_ROW(row), selected);
}


/* An address the server refused goes back to the one that counts, while one the user still types stays */
static void show_address(AccessEditor *editor, const ChatAccess *access) {
	g_autofree char *server = g_strdup_printf(":%s", access->server);

	gtk_label_set_text(GTK_LABEL(editor->server), server);
	gtk_widget_set_visible(editor->copy_address, access->address[0] != '\0');
	if (!editor->is_saving_address && g_strcmp0(editor->shown_address, access->address) == 0)
		return;
	editor->is_saving_address = FALSE;
	g_set_str(&editor->shown_address, access->address);
	/* Any new text shows the button that saves it */
	adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(editor->address), FALSE);
	gtk_editable_set_text(GTK_EDITABLE(editor->address), access->address);
	adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(editor->address), TRUE);
}


static void show_right_holders(AccessEditor *editor, const ChatAccess *access) {
	for (guint index = 0; index < editor->rights->len; index++) {
		GtkWidget *row = editor->rights->pdata[index];
		gint64 role = 0;
		gboolean is_known = access->rights
			&& g_variant_lookup(access->rights, g_object_get_data(G_OBJECT(row), "right"), "x", &role);
		if (!is_on_its_way(row, (guint)role, access->is_refused))
			adw_combo_row_set_selected(ADW_COMBO_ROW(row), (guint)role);
		gtk_widget_set_visible(row, is_known);
	}
	gtk_widget_set_visible(editor->right_group, access->can_change_rights);
}


static void show_upgrade(AccessEditor *editor, const ChatAccess *access) {
	gtk_widget_set_visible(editor->upgrade, access->can_upgrade);
	gtk_widget_set_sensitive(editor->upgrade, !access->is_upgrading);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(editor->upgrade), access->is_upgrading ? TEXT_UPGRADING : TEXT_UPGRADE);
}


gboolean is_open_to_anyone(const ChatAccess *access) {
	return access->entry && (g_str_equal(access->entry, "anyone") || g_str_equal(access->entry, "asking"));
}


/* An address and the public search only help a chat that is open to anyone */
void show_access(AccessEditor *editor, const ChatAccess *access) {
	/* The old room, which lies below the dialog, offers the new one once that is there */
	gboolean has_moved = editor->is_upgrading && !access->is_upgrading && !access->can_upgrade;
	gboolean is_found = is_open_to_anyone(access);

	if (!access->entry)
		return;
	editor->is_showing = TRUE;
	show_choices(editor->entry, access->entries, access->entry, describe_entry, access);
	show_choices(editor->history, access->histories, access->history, describe_history, access);
	/* Only an invite hands over the keys of the older messages, and the library drops those from a person it never met */
	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(editor->history_group),
		access->is_encrypted && g_str_equal(access->history, "all") ? TEXT_HISTORY_ENCRYPTED : NULL);
	show_address(editor, access);
	if (!is_on_its_way(editor->listed, access->is_listed, access->is_refused))
		adw_switch_row_set_active(ADW_SWITCH_ROW(editor->listed), access->is_listed);
	show_right_holders(editor, access);
	editor->is_showing = FALSE;
	gtk_widget_set_sensitive(editor->entry, access->can_change_entry);
	gtk_widget_set_sensitive(editor->history, access->can_change_history);
	gtk_widget_set_visible(editor->address, access->can_change_address && is_found);
	gtk_widget_set_visible(editor->listed, access->can_change_address && is_found);
	gtk_widget_set_visible(editor->encrypt, access->can_encrypt && !access->is_encrypted && !editor->is_space);
	show_upgrade(editor, access);
	gtk_widget_set_visible(editor->final_group, gtk_widget_get_visible(editor->encrypt) || access->can_upgrade);
	editor->is_upgrading = access->is_upgrading;
	/* The editor may be gone after this */
	if (has_moved)
		adw_dialog_close(ADW_DIALOG(gtk_widget_get_ancestor(editor->view, ADW_TYPE_DIALOG)));
}


static GtkWidget *add_row(GtkWidget *group, GtkWidget *row, const char *title, const char *signal, GCallback followed,
	AccessEditor *editor) {
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	g_signal_connect(row, signal, followed, editor);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
	return row;
}


static void add_rights(AccessEditor *editor) {
	const struct {
		const char *name, *title;
	} RIGHTS[] = {
		{"write", TEXT_RIGHT_WRITE},
		{"share-live", TEXT_RIGHT_SHARE_LIVE},
		{"talk", TEXT_RIGHT_TALK},
		{"mention-everyone", TEXT_RIGHT_MENTION_EVERYONE},
		{"pin", TEXT_RIGHT_PIN},
		{"arrange", TEXT_RIGHT_ARRANGE},
		{"invite", TEXT_RIGHT_INVITE},
		{"describe", TEXT_RIGHT_DESCRIBE},
		{"delete", TEXT_RIGHT_DELETE},
		{"remove", TEXT_RIGHT_REMOVE},
		{"ban", TEXT_RIGHT_BAN},
	};
	g_autoptr(GtkStringList) holders = gtk_string_list_new((const char *const[]){TEXT_HOLDERS_EVERYONE,
		TEXT_HOLDERS_MODERATORS, TEXT_HOLDERS_ADMINS, NULL});

	editor->rights = g_ptr_array_new();
	for (guint index = 0; index < G_N_ELEMENTS(RIGHTS); index++) {
		GtkWidget *row = adw_combo_row_new();
		g_object_set_data(G_OBJECT(row), "right", (gpointer)RIGHTS[index].name);
		adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(holders));
		add_row(editor->right_group, row, RIGHTS[index].title, "notify::selected", G_CALLBACK(follow_right), editor);
		g_ptr_array_add(editor->rights, row);
	}
}


AdwNavigationPage *create_access_page(Session *session, const char *room_id, gboolean is_space, AccessEditor **shown) {
	AccessEditor *editor = g_new0(AccessEditor, 1);
	GtkWidget *view = adw_toolbar_view_new();
	GtkWidget *page = adw_preferences_page_new();
	GtkWidget *joining = adw_preferences_group_new();

	editor->session = session;
	editor->room_id = g_strdup(room_id);
	editor->is_space = is_space;
	editor->view = view;
	editor->history_group = adw_preferences_group_new();
	editor->right_group = adw_preferences_group_new();
	editor->final_group = adw_preferences_group_new();
	editor->entry = add_row(joining, adw_combo_row_new(), TEXT_ENTRY, "notify::selected", G_CALLBACK(follow_entry), editor);
	/* The name of a space may be long, and a value beside its title is cut off */
	adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(editor->entry), TRUE);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(editor->entry), FALSE);
	editor->history = add_row(editor->history_group, adw_combo_row_new(), TEXT_HISTORY, "notify::selected",
		G_CALLBACK(follow_history), editor);
	adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(editor->history), TRUE);
	gtk_widget_set_visible(editor->history_group, !is_space);
	editor->address = add_row(joining, create_saved_entry(), TEXT_PUBLIC_ADDRESS, "apply", G_CALLBACK(apply_address), editor);
	editor->server = gtk_label_new(NULL);
	gtk_label_set_ellipsize(GTK_LABEL(editor->server), PANGO_ELLIPSIZE_END);
	gtk_widget_add_css_class(editor->server, "dim-label");
	adw_entry_row_add_suffix(ADW_ENTRY_ROW(editor->address), editor->server);
	editor->copy_address = create_icon_button("edit-copy-symbolic", TEXT_COPY, G_CALLBACK(click_copy_address), editor);
	adw_entry_row_add_suffix(ADW_ENTRY_ROW(editor->address), editor->copy_address);
	editor->listed = add_row(joining, adw_switch_row_new(), TEXT_LISTED, "notify::active", G_CALLBACK(follow_listed), editor);
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(editor->right_group), TEXT_RIGHTS);
	add_rights(editor);
	editor->encrypt = add_row(editor->final_group, adw_button_row_new(), TEXT_ENCRYPT, "activated", G_CALLBACK(click_encrypt),
		editor);
	editor->upgrade = add_row(editor->final_group, adw_button_row_new(), TEXT_UPGRADE, "activated", G_CALLBACK(click_upgrade),
		editor);
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(joining));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(editor->history_group));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(editor->right_group));
	adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(editor->final_group));
	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page);
	g_object_set_data_full(G_OBJECT(view), "access-editor", editor, free_editor);
	*shown = editor;
	return adw_navigation_page_new_with_tag(view, TEXT_PERMISSIONS, "access");
}
