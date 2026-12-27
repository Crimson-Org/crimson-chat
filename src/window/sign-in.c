#include <adwaita.h>

#include "common/app/browser.h"
#include "common/storage/key-store.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "window/sign-in.h"

#define FORM_WIDTH 336
/* The last username and server, so signing in again, such as after a session ended, takes only the password */
#define LAST_SIGN_IN_FILE "sign-in.ini"
#define LAST_SIGN_IN_GROUP "SignIn"
/* A server is checked once typing pauses, rather than at each letter */
#define CHECK_DELAY_MILLISECONDS 400

typedef struct {
	Session *session;
	AdwEntryRow *server, *user;
	AdwPasswordEntryRow *password;
	GtkWidget *status, *views, *fields, *problem, *button, *button_label, *spinner, *create_button;
	guint check_source;
	/* The user asked to sign in while the server was still being checked, so the answer carries it on */
	gboolean wants_to_continue;
	gboolean was_waiting_for_browser;
	/* The last sign in page sent to the browser, so each opens once, and why the last sign in failed */
	char *opened_page, *failure;
} SignInPage;


static void free_sign_in_page(gpointer data) {
	SignInPage *page = data;

	g_clear_handle_id(&page->check_source, g_source_remove);
	g_free(page->opened_page);
	g_free(page->failure);
	g_free(page);
}


static void remember_sign_in(SignInPage *page) {
	g_autofree char *path = get_state_file_path(LAST_SIGN_IN_FILE);
	g_autoptr(GKeyFile) file = g_key_file_new();

	g_key_file_set_string(file, LAST_SIGN_IN_GROUP, "user", gtk_editable_get_text(GTK_EDITABLE(page->user)));
	g_key_file_set_string(file, LAST_SIGN_IN_GROUP, "server", gtk_editable_get_text(GTK_EDITABLE(page->server)));
	save_private_key_file(file, path);
}


static void fill_last_sign_in(SignInPage *page) {
	g_autofree char *path = get_state_file_path(LAST_SIGN_IN_FILE);
	g_autoptr(GKeyFile) file = load_key_file(path, G_KEY_FILE_NONE);
	g_autofree char *user = g_key_file_get_string(file, LAST_SIGN_IN_GROUP, "user", NULL);
	g_autofree char *server = g_key_file_get_string(file, LAST_SIGN_IN_GROUP, "server", NULL);

	gtk_editable_set_text(GTK_EDITABLE(page->user), user ? user : "");
	gtk_editable_set_text(GTK_EDITABLE(page->server), server && server[0] ? server : TEXT_DEFAULT_SERVER);
}


static const char *get_server(SignInPage *page) {
	return gtk_editable_get_text(GTK_EDITABLE(page->server));
}


/* The session's answer only counts for the server the form shows now */
static ServerKind get_server_kind(SignInPage *page) {
	if (g_strcmp0(get_server(page), page->session->checked_server) != 0)
		return SERVER_CHECKING;
	return page->session->server_kind;
}


static void set_failure(SignInPage *page, const char *failure) {
	g_free(page->failure);
	page->failure = failure && failure[0] ? g_strdup(failure) : NULL;
}


static void focus_sign_in(SignInPage *page) {
	const char *user = gtk_editable_get_text(GTK_EDITABLE(page->user));

	if (get_server_kind(page) != SERVER_PASSWORD)
		gtk_widget_grab_focus(page->button);
	else
		gtk_widget_grab_focus(user[0] ? GTK_WIDGET(page->password) : GTK_WIDGET(page->user));
}


static void continue_sign_in(SignInPage *page) {
	const char *user = gtk_editable_get_text(GTK_EDITABLE(page->user));
	const char *password = gtk_editable_get_text(GTK_EDITABLE(page->password));

	if (!get_server(page)[0] || page->session->state == SESSION_SIGNING_IN)
		return;
	switch (get_server_kind(page)) {
	case SERVER_CHECKING:
		page->wants_to_continue = TRUE;
		update_sign_in_page(page->status);
		break;
	case SERVER_WEB:
		set_failure(page, NULL);
		remember_sign_in(page);
		sign_in_on_web(page->session, get_server(page), FALSE);
		break;
	case SERVER_PASSWORD:
		if (!user[0] || !password[0]) {
			gtk_widget_grab_focus(user[0] ? GTK_WIDGET(page->password) : GTK_WIDGET(page->user));
			break;
		}
		set_failure(page, NULL);
		remember_sign_in(page);
		sign_in(page->session, get_server(page), user, password);
		break;
	/* It may answer by now, such as after the network came back */
	case SERVER_UNUSABLE:
		page->wants_to_continue = TRUE;
		check_server(page->session, get_server(page));
		update_sign_in_page(page->status);
		break;
	}
}


static void click_sign_in(GtkButton *button, SignInPage *page) {
	continue_sign_in(page);
}


static void press_enter(AdwEntryRow *row, SignInPage *page) {
	continue_sign_in(page);
}


static void click_create_account(GtkButton *button, SignInPage *page) {
	set_failure(page, NULL);
	remember_sign_in(page);
	sign_in_on_web(page->session, get_server(page), TRUE);
}


static void show_browser_failure(gpointer data) {
	SignInPage *page = data;

	set_failure(page, TEXT_BROWSER_FAILED);
	update_sign_in_page(page->status);
}


static void open_sign_in_page(SignInPage *page) {
	g_free(page->opened_page);
	page->opened_page = g_strdup(page->session->sign_in_page);
	open_in_browser(page->session->sign_in_page, show_browser_failure, page);
}


static void click_open_again(GtkButton *button, SignInPage *page) {
	if (page->session->sign_in_page)
		open_sign_in_page(page);
}


static void click_cancel(GtkButton *button, SignInPage *page) {
	cancel_sign_in(page->session);
}


static gboolean check_typed_server(gpointer data) {
	SignInPage *page = data;

	page->check_source = 0;
	if (get_server(page)[0])
		check_server(page->session, get_server(page));
	return G_SOURCE_REMOVE;
}


static void follow_server(GtkEditable *server, SignInPage *page) {
	g_clear_handle_id(&page->check_source, g_source_remove);
	page->check_source = g_timeout_add(CHECK_DELAY_MILLISECONDS, check_typed_server, page);
	set_failure(page, NULL);
	update_sign_in_page(page->status);
}


/* A full user ID such as @alice:example.org names its own server, so the server row follows it */
static void follow_user(GtkEditable *user, SignInPage *page) {
	const char *text = gtk_editable_get_text(user);
	const char *colon = text[0] == '@' ? strchr(text, ':') : NULL;

	if (colon && colon[1])
		gtk_editable_set_text(GTK_EDITABLE(page->server), colon + 1);
	set_failure(page, NULL);
	update_sign_in_page(page->status);
}


static void follow_password(GtkEditable *password, SignInPage *page) {
	set_failure(page, NULL);
	update_sign_in_page(page->status);
}


static void press_enter_in_user(AdwEntryRow *row, SignInPage *page) {
	gtk_widget_grab_focus(GTK_WIDGET(page->password));
}


static GtkWidget *create_pill_button(const char *label, const char *style) {
	GtkWidget *button = gtk_button_new_with_label(label);

	gtk_widget_add_css_class(button, style);
	gtk_widget_add_css_class(button, "pill");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	return button;
}


static GtkWidget *create_form(SignInPage *page) {
	GtkWidget *form = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *fields = gtk_list_box_new();
	GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SNUG);

	page->server = ADW_ENTRY_ROW(adw_entry_row_new());
	page->user = ADW_ENTRY_ROW(adw_entry_row_new());
	page->password = ADW_PASSWORD_ENTRY_ROW(adw_password_entry_row_new());
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->server), TEXT_SERVER);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->user), TEXT_USERNAME);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(page->password), TEXT_PASSWORD);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(fields), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(fields, "boxed-list");
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(page->server));
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(page->user));
	gtk_list_box_append(GTK_LIST_BOX(fields), GTK_WIDGET(page->password));

	page->spinner = create_loading_spinner();
	page->button_label = gtk_label_new(TEXT_SIGN_IN);
	gtk_box_append(GTK_BOX(button_box), page->spinner);
	gtk_box_append(GTK_BOX(button_box), page->button_label);
	gtk_widget_set_halign(button_box, GTK_ALIGN_CENTER);
	page->button = create_pill_button(TEXT_SIGN_IN, "suggested-action");
	gtk_button_set_child(GTK_BUTTON(page->button), button_box);
	page->create_button = create_pill_button(TEXT_CREATE_ACCOUNT, "flat");

	page->fields = fields;
	gtk_box_append(GTK_BOX(form), fields);
	gtk_box_append(GTK_BOX(form), page->button);
	gtk_box_append(GTK_BOX(form), page->create_button);

	g_signal_connect(page->button, "clicked", G_CALLBACK(click_sign_in), page);
	g_signal_connect(page->create_button, "clicked", G_CALLBACK(click_create_account), page);
	g_signal_connect(page->server, "entry-activated", G_CALLBACK(press_enter), page);
	g_signal_connect(page->user, "entry-activated", G_CALLBACK(press_enter_in_user), page);
	g_signal_connect(page->password, "entry-activated", G_CALLBACK(press_enter), page);
	return form;
}


static GtkWidget *create_browser_view(SignInPage *page) {
	GtkWidget *view = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *spinner = create_loading_spinner();
	GtkWidget *open_again = create_pill_button(TEXT_OPEN_PAGE_AGAIN, "suggested-action");
	GtkWidget *cancel = create_pill_button(TEXT_CANCEL, "flat");

	gtk_box_append(GTK_BOX(view), spinner);
	gtk_box_append(GTK_BOX(view), open_again);
	gtk_box_append(GTK_BOX(view), cancel);
	g_signal_connect(open_again, "clicked", G_CALLBACK(click_open_again), page);
	g_signal_connect(cancel, "clicked", G_CALLBACK(click_cancel), page);
	return view;
}


GtkWidget *create_sign_in_page(Session *session) {
	SignInPage *page = g_new0(SignInPage, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);

	page->session = session;
	page->status = adw_status_page_new();
	page->views = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(page->views), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_stack_set_vhomogeneous(GTK_STACK(page->views), FALSE);
	gtk_stack_add_named(GTK_STACK(page->views), create_form(page), "form");
	gtk_stack_add_named(GTK_STACK(page->views), create_browser_view(page), "browser");

	page->problem = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(page->problem), TRUE);
	gtk_label_set_justify(GTK_LABEL(page->problem), GTK_JUSTIFY_CENTER);
	gtk_widget_add_css_class(page->problem, "error");

	gtk_box_append(GTK_BOX(box), page->views);
	gtk_box_append(GTK_BOX(box), page->problem);
	gtk_widget_set_size_request(box, FORM_WIDTH, -1);
	gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
	adw_status_page_set_icon_name(ADW_STATUS_PAGE(page->status), "io.github.CrimsonOrg.CrimsonChat");
	adw_status_page_set_child(ADW_STATUS_PAGE(page->status), box);
	g_object_set_data_full(G_OBJECT(page->status), "sign-in", page, free_sign_in_page);

	fill_last_sign_in(page);
	g_signal_connect(page->server, "changed", G_CALLBACK(follow_server), page);
	g_signal_connect(page->user, "changed", G_CALLBACK(follow_user), page);
	g_signal_connect(page->password, "changed", G_CALLBACK(follow_password), page);
	update_sign_in_page(page->status);
	return page->status;
}


static void show_form(SignInPage *page, ServerKind kind, gboolean is_busy) {
	const char *user = gtk_editable_get_text(GTK_EDITABLE(page->user));
	const char *password = gtk_editable_get_text(GTK_EDITABLE(page->password));
	gboolean is_password = kind == SERVER_PASSWORD;
	gboolean is_checking = page->wants_to_continue && kind == SERVER_CHECKING;
	gboolean is_ready = get_server(page)[0] && (!is_password || (user[0] && password[0]));

	adw_status_page_set_title(ADW_STATUS_PAGE(page->status), TEXT_SIGN_IN_TITLE);
	adw_status_page_set_description(ADW_STATUS_PAGE(page->status), NULL);
	gtk_widget_set_visible(GTK_WIDGET(page->user), is_password);
	gtk_widget_set_visible(GTK_WIDGET(page->password), is_password);
	gtk_widget_set_sensitive(page->fields, !is_busy);
	gtk_widget_set_visible(page->spinner, is_busy || is_checking);
	gtk_label_set_text(GTK_LABEL(page->button_label), is_busy ? TEXT_SIGNING_IN : TEXT_SIGN_IN);
	gtk_widget_set_sensitive(page->button, !is_busy && !is_checking && is_ready);
	gtk_widget_set_visible(page->create_button, kind == SERVER_WEB && page->session->can_create_account);
	gtk_widget_set_sensitive(page->create_button, !is_busy);
	gtk_stack_set_visible_child_name(GTK_STACK(page->views), "form");
}


static void show_browser_view(SignInPage *page) {
	adw_status_page_set_title(ADW_STATUS_PAGE(page->status), TEXT_CONTINUE_IN_BROWSER_TITLE);
	adw_status_page_set_description(ADW_STATUS_PAGE(page->status), TEXT_CONTINUE_IN_BROWSER_DESCRIPTION);
	gtk_stack_set_visible_child_name(GTK_STACK(page->views), "browser");
	if (g_strcmp0(page->opened_page, page->session->sign_in_page) != 0)
		open_sign_in_page(page);
}


/* Once the browser came back, the window comes forward, so the user sees the chats arrive. A cancelled or failed
 * sign in puts the keyboard back on the form */
static void follow_browser(SignInPage *page, gboolean is_waiting) {
	GtkRoot *window = gtk_widget_get_root(page->status);
	gboolean has_left_browser = page->was_waiting_for_browser && !is_waiting;

	page->was_waiting_for_browser = is_waiting;
	if (has_left_browser && page->session->state == SESSION_SIGNED_OUT)
		focus_sign_in(page);
	else if (has_left_browser && GTK_IS_WINDOW(window))
		gtk_window_present(GTK_WINDOW(window));
}


void update_sign_in_page(GtkWidget *widget) {
	SignInPage *page = g_object_get_data(G_OBJECT(widget), "sign-in");
	ServerKind kind = get_server_kind(page);
	gboolean is_busy = page->session->state == SESSION_SIGNING_IN;
	gboolean is_waiting = is_busy && page->session->sign_in_page;
	const char *problem = kind == SERVER_UNUSABLE ? page->session->server_problem
		: page->failure ? page->failure : page->session->problem;

	/* The password has done its work, and the next one to sign in must not find it here */
	if (is_signed_in(page->session) && gtk_editable_get_text(GTK_EDITABLE(page->password))[0])
		gtk_editable_set_text(GTK_EDITABLE(page->password), "");
	gtk_label_set_text(GTK_LABEL(page->problem), problem ? problem : "");
	gtk_widget_set_visible(page->problem, problem && problem[0]);
	if (is_waiting)
		show_browser_view(page);
	else
		show_form(page, kind, is_busy);
	follow_browser(page, is_waiting);
	if (page->wants_to_continue && kind != SERVER_CHECKING) {
		page->wants_to_continue = FALSE;
		if (kind != SERVER_UNUSABLE)
			continue_sign_in(page);
	}
}


void show_sign_in_problem(GtkWidget *widget, const char *problem) {
	SignInPage *page = g_object_get_data(G_OBJECT(widget), "sign-in");

	set_failure(page, problem);
	update_sign_in_page(widget);
	if (page->failure && gtk_widget_get_visible(GTK_WIDGET(page->password)))
		gtk_widget_grab_focus(GTK_WIDGET(page->password));
}


void focus_sign_in_page(GtkWidget *widget) {
	focus_sign_in(g_object_get_data(G_OBJECT(widget), "sign-in"));
}


void enter_sign_in_page(GtkWidget *widget) {
	SignInPage *page = g_object_get_data(G_OBJECT(widget), "sign-in");

	if (get_server(page)[0])
		check_server(page->session, get_server(page));
	update_sign_in_page(widget);
	focus_sign_in(page);
}
