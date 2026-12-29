#include <adwaita.h>

#include "common/app/browser.h"
#include "common/storage/key-store.h"
#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "widgets/pill-button.h"
#include "widgets/wrapped-label.h"
#include "window/sign-in.h"

#define FORM_WIDTH 360
/* The last username and server, so signing in again, such as after a session ended, takes only the password */
#define LAST_SIGN_IN_FILE "sign-in.ini"
#define LAST_SIGN_IN_GROUP "SignIn"
/* A server is checked once typing pauses, rather than at each letter */
#define CHECK_DELAY_MILLISECONDS 400

typedef struct {
	Session *session;
	AdwEntryRow *server, *user;
	AdwPasswordEntryRow *password;
	GtkWidget *status, *views, *fields, *button, *browser_advice, *open_again;
	/* What shows under the button: Create Account and why the last sign in failed, or why the server is unusable */
	GtkWidget *answers, *create_place, *create_button, *problem, *server_problem;
	guint check_source;
	/* The user asked to sign in while the server was still being checked, so the answer carries it on */
	gboolean wants_to_continue;
	/* What the last server that answered needs, which the form keeps while the next one is checked */
	gboolean needs_password, can_create_account;
	/* The user makes a new account rather than signing in to theirs */
	gboolean is_creating;
	/* The browser showed the page of the server, and the user was signing in */
	gboolean was_page_open, was_signing_in;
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
	page->is_creating = FALSE;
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
	page->is_creating = TRUE;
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
	if (!page->session->sign_in_page)
		return;
	set_failure(page, NULL);
	update_sign_in_page(page->status);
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
	/* The wish was about the server before */
	page->wants_to_continue = FALSE;
	set_failure(page, NULL);
	update_sign_in_page(page->status);
}


static void follow_account(GtkEditable *row, SignInPage *page) {
	set_failure(page, NULL);
	update_sign_in_page(page->status);
}


/* A server that could not be reached without a network may answer now */
static void follow_network(GNetworkMonitor *monitor, gboolean is_available, GtkWidget *widget) {
	SignInPage *page = g_object_get_data(G_OBJECT(widget), "sign-in");

	if (is_available && page->session->state == SESSION_SIGNED_OUT && get_server_kind(page) == SERVER_UNUSABLE)
		check_server(page->session, get_server(page));
}


static void press_enter_in_user(AdwEntryRow *row, SignInPage *page) {
	gtk_widget_grab_focus(GTK_WIDGET(page->password));
}


static GtkWidget *create_problem_label(void) {
	GtkWidget *label = create_wrapped_label(NULL);

	gtk_widget_add_css_class(label, "error");
	gtk_widget_set_valign(label, GTK_ALIGN_START);
	return label;
}


/* Keeps the size of its largest page, so nothing around it moves */
static GtkWidget *create_fading_stack(void) {
	GtkWidget *stack = gtk_stack_new();

	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	return stack;
}


static GtkWidget *create_form(SignInPage *page) {
	GtkWidget *form = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *account = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *fields = gtk_list_box_new();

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

	page->button = create_busy_button(TEXT_SIGN_IN, "suggested-action");
	page->create_button = create_busy_button(TEXT_CREATE_ACCOUNT, "flat");
	/* The button only shows once the server says that it makes accounts, in a place that is kept for it */
	page->create_place = create_fading_stack();
	gtk_stack_add_named(GTK_STACK(page->create_place), adw_bin_new(), "none");
	gtk_stack_add_named(GTK_STACK(page->create_place), page->create_button, "create");

	page->problem = create_problem_label();
	page->server_problem = create_problem_label();
	gtk_box_append(GTK_BOX(account), page->create_place);
	gtk_box_append(GTK_BOX(account), page->problem);
	page->answers = create_fading_stack();
	gtk_stack_add_named(GTK_STACK(page->answers), account, "account");
	gtk_stack_add_named(GTK_STACK(page->answers), page->server_problem, "server-problem");

	page->fields = fields;
	gtk_box_append(GTK_BOX(form), fields);
	gtk_box_append(GTK_BOX(form), page->button);
	gtk_box_append(GTK_BOX(form), page->answers);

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
	GtkWidget *cancel = create_pill_button(TEXT_CANCEL, "flat");

	page->browser_advice = create_wrapped_label(NULL);
	page->open_again = create_pill_button(TEXT_OPEN_PAGE_AGAIN, "suggested-action");
	gtk_box_append(GTK_BOX(view), page->browser_advice);
	gtk_box_append(GTK_BOX(view), spinner);
	gtk_box_append(GTK_BOX(view), page->open_again);
	gtk_box_append(GTK_BOX(view), cancel);
	g_signal_connect(page->open_again, "clicked", G_CALLBACK(click_open_again), page);
	g_signal_connect(cancel, "clicked", G_CALLBACK(click_cancel), page);
	return view;
}


GtkWidget *create_sign_in_page(Session *session) {
	SignInPage *page = g_new0(SignInPage, 1);
	GtkWidget *clamp = adw_clamp_new();

	page->session = session;
	page->status = adw_status_page_new();
	page->views = create_fading_stack();
	gtk_stack_add_named(GTK_STACK(page->views), create_form(page), "form");
	gtk_stack_add_named(GTK_STACK(page->views), create_browser_view(page), "browser");

	adw_clamp_set_child(ADW_CLAMP(clamp), page->views);
	adw_clamp_set_maximum_size(ADW_CLAMP(clamp), FORM_WIDTH);
	adw_clamp_set_tightening_threshold(ADW_CLAMP(clamp), FORM_WIDTH);
	adw_status_page_set_icon_name(ADW_STATUS_PAGE(page->status), "io.github.CrimsonOrg.CrimsonChat");
	adw_status_page_set_child(ADW_STATUS_PAGE(page->status), clamp);
	g_object_set_data_full(G_OBJECT(page->status), "sign-in", page, free_sign_in_page);

	fill_last_sign_in(page);
	g_signal_connect(page->server, "changed", G_CALLBACK(follow_server), page);
	g_signal_connect(page->user, "changed", G_CALLBACK(follow_account), page);
	g_signal_connect(page->password, "changed", G_CALLBACK(follow_account), page);
	g_signal_connect_object(g_network_monitor_get_default(), "network-changed", G_CALLBACK(follow_network), page->status, 0);
	update_sign_in_page(page->status);
	return page->status;
}


static void show_form(SignInPage *page, ServerKind kind, gboolean is_busy) {
	const char *user = gtk_editable_get_text(GTK_EDITABLE(page->user));
	const char *password = gtk_editable_get_text(GTK_EDITABLE(page->password));
	gboolean is_checking = page->wants_to_continue && kind == SERVER_CHECKING;
	/* A server that did not answer is asked again, whatever the fields of the last one hold */
	gboolean is_filled = !page->needs_password || kind == SERVER_UNUSABLE || (user[0] && password[0]);
	gboolean is_ready = get_server(page)[0] && is_filled;

	adw_status_page_set_title(ADW_STATUS_PAGE(page->status), TEXT_SIGN_IN_TITLE);
	gtk_widget_set_visible(GTK_WIDGET(page->user), page->needs_password);
	gtk_widget_set_visible(GTK_WIDGET(page->password), page->needs_password);
	gtk_widget_set_sensitive(page->fields, !is_busy);
	gtk_widget_set_sensitive(page->button, !is_busy && !is_checking && is_ready);
	set_button_busy(page->button, is_checking || (is_busy && !page->is_creating));
	gtk_widget_set_visible(page->create_place, !page->needs_password);
	gtk_widget_set_sensitive(page->create_button, !is_busy && kind == SERVER_WEB);
	set_button_busy(page->create_button, is_busy && page->is_creating);
	gtk_stack_set_visible_child_name(GTK_STACK(page->create_place), page->can_create_account ? "create" : "none");
	gtk_stack_set_visible_child_name(GTK_STACK(page->views), "form");
}


/* The page of the server is empty once the browser came back from it */
static void show_browser_view(SignInPage *page) {
	gboolean is_open = page->session->sign_in_page[0] != '\0';

	adw_status_page_set_title(ADW_STATUS_PAGE(page->status), is_open ? TEXT_CONTINUE_IN_BROWSER_TITLE : TEXT_SIGNING_IN);
	gtk_label_set_text(GTK_LABEL(page->browser_advice), !is_open ? "" : page->failure ? page->failure
		: page->is_creating ? TEXT_CREATE_IN_BROWSER : TEXT_SIGN_IN_IN_BROWSER);
	gtk_widget_set_sensitive(page->open_again, is_open);
	gtk_stack_set_visible_child_name(GTK_STACK(page->views), "browser");
	if (is_open && g_strcmp0(page->opened_page, page->session->sign_in_page) != 0)
		open_sign_in_page(page);
}


/* Once the browser came back, the window comes forward, so the user sees the chats arrive */
static void follow_browser(SignInPage *page) {
	GtkRoot *window = gtk_widget_get_root(page->status);
	const char *address = page->session->sign_in_page;
	gboolean is_page_open = address && address[0];
	gboolean has_come_back = page->was_page_open && !is_page_open && page->session->state != SESSION_SIGNED_OUT;

	page->was_page_open = is_page_open;
	if (has_come_back && GTK_IS_WINDOW(window))
		gtk_window_present(GTK_WINDOW(window));
}


/* The form takes no keys while it waits for a server, so afterwards the keyboard goes back to it */
static void return_keyboard(SignInPage *page) {
	GtkRoot *window = gtk_widget_get_root(page->status);
	gboolean is_signed_out = page->session->state == SESSION_SIGNED_OUT;
	gboolean has_no_focus = window && !gtk_root_get_focus(window);

	if (is_signed_out && (page->was_signing_in || has_no_focus))
		focus_sign_in(page);
	page->was_signing_in = page->session->state == SESSION_SIGNING_IN;
}


static void follow_server_needs(SignInPage *page, ServerKind kind) {
	if (kind == SERVER_CHECKING)
		return;
	if (kind != SERVER_UNUSABLE)
		page->needs_password = kind == SERVER_PASSWORD;
	page->can_create_account = kind == SERVER_WEB && page->session->can_create_account;
}


/* Most problems take two lines, which the page keeps free for them, so nothing moves when one shows */
static void show_problem(GtkWidget *label, const char *problem) {
	g_autofree char *lines = g_strconcat(problem ? problem : "", problem && strchr(problem, '\n') ? "" : "\n", NULL);

	gtk_label_set_text(GTK_LABEL(label), lines);
}


static void show_problems(SignInPage *page, ServerKind kind) {
	show_problem(page->problem, page->failure ? page->failure : page->session->problem);
	/* The words stay while they fade out */
	if (kind == SERVER_UNUSABLE)
		show_problem(page->server_problem, page->session->server_problem);
	gtk_stack_set_visible_child_name(GTK_STACK(page->answers), kind == SERVER_UNUSABLE ? "server-problem" : "account");
}


void update_sign_in_page(GtkWidget *widget) {
	SignInPage *page = g_object_get_data(G_OBJECT(widget), "sign-in");
	ServerKind kind = get_server_kind(page);

	/* The page leaves the window as it was, and the password has done its work, so the next one to sign in must not
	 * find it here */
	if (is_signed_in(page->session)) {
		gtk_editable_set_text(GTK_EDITABLE(page->password), "");
		follow_browser(page);
		return;
	}
	follow_server_needs(page, kind);
	show_problems(page, kind);
	if (page->session->sign_in_page)
		show_browser_view(page);
	else
		show_form(page, kind, page->session->state == SESSION_SIGNING_IN);
	follow_browser(page);
	return_keyboard(page);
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
