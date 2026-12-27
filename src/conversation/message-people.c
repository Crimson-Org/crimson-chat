#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/message-meta.h"
#include "conversation/message-people.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/people-list.h"
#include "widgets/hover-card.h"
#include "widgets/over-chat.h"

/* How many people a card has room for */
enum { MOST_LINES = 6 };

/* The message, and the reaction unless it is about its readers, that a button of a card lists everyone for */
typedef struct {
	Session *session;
	char *event_id, *reaction;
} Question;


static void free_question(gpointer data, GClosure *closure) {
	Question *question = data;

	g_free(question->event_id);
	g_free(question->reaction);
	g_free(question);
}


static char *describe_reading(CrimsonRoom *reader) {
	return reader->time > 0 ? describe_moment(reader->time) : g_strdup("");
}


/* A reaction is any text its sender likes, or the address of a picture */
static const char *name_reaction(const char *reaction) {
	return g_str_has_prefix(reaction, "mxc://") ? TEXT_CUSTOM_EMOJI : reaction;
}


static char *describe_reaction(CrimsonRoom *reactor) {
	return g_strdup(name_reaction(reactor->preview));
}


static void open_person_page(GtkWidget *list, CrimsonRoom *person, gpointer data) {
	gtk_widget_activate_action(list, "win.show-person", "(sss)", person->id, person->name, person->avatar);
}


static void present_people(GtkWidget *parent, Session *session, const char *title, GListModel *people,
	const PeopleKind *kind) {
	/* Cuts a row in half when more of them follow */
	const int WIDTH = 380, HEIGHT = 450;
	AdwDialog *dialog = adw_dialog_new();
	GtkWidget *view = adw_toolbar_view_new();

	adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
	adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), create_people_list(session, people, kind, NULL));
	adw_dialog_set_title(dialog, title);
	adw_dialog_set_content_width(dialog, WIDTH);
	adw_dialog_set_content_height(dialog, HEIGHT);
	adw_dialog_set_child(dialog, view);
	keep_over_chat(dialog);
	adw_dialog_present(dialog, parent);
}


static gboolean has_reaction(gpointer reactor, gpointer reaction) {
	return g_str_equal(CRIMSON_ROOM(reactor)->preview, reaction);
}


static GListModel *list_reactors(Session *session, const char *reaction) {
	GListModel *everyone = g_object_ref(G_LIST_MODEL(session->reactors));

	if (!reaction)
		return everyone;
	return G_LIST_MODEL(gtk_filter_list_model_new(everyone,
		GTK_FILTER(gtk_custom_filter_new(has_reaction, g_strdup(reaction), g_free))));
}


void present_reactors(GtkWidget *parent, Session *session, const char *event_id, const char *reaction) {
	static const PeopleKind EVERY = {.describe = describe_reaction, .detail_class = "title-3", .open = open_person_page};
	static const PeopleKind SAME = {.open = open_person_page};
	g_autoptr(GListModel) reactors = list_reactors(session, reaction);

	find_reactors(session, event_id);
	present_people(parent, session, reaction ? name_reaction(reaction) : TEXT_REACTIONS, reactors, reaction ? &SAME : &EVERY);
}


static void click_show_all(GtkButton *button, Question *question) {
	static const PeopleKind KIND = {.describe = describe_reading, .detail_class = "dim-label", .open = open_person_page};
	GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(button)));

	if (question->reaction) {
		present_reactors(window, question->session, question->event_id, question->reaction);
	} else {
		find_readers(question->session, question->event_id, G_MAXUINT);
		present_people(window, question->session, TEXT_READERS, G_LIST_MODEL(question->session->readers), &KIND);
	}
	close_hover_card(GTK_WIDGET(button));
}


static GtkWidget *create_card_button(GtkWidget *content) {
	GtkWidget *button = gtk_button_new();

	gtk_button_set_child(GTK_BUTTON(button), content);
	gtk_widget_set_focus_on_click(button, FALSE);
	gtk_widget_add_css_class(button, "flat");
	return button;
}


static GtkWidget *create_person_button(CrimsonRoom *person, const char *detail) {
	const int AVATAR_SIZE = 28, WIDEST_NAME = 24;
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SNUG);
	GtkWidget *avatar = adw_avatar_new(AVATAR_SIZE, NULL, TRUE), *name = gtk_label_new(person->name);
	GtkWidget *button = create_card_button(box), *note = gtk_label_new(detail);

	show_avatar(ADW_AVATAR(avatar), person->name, person->avatar);
	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(name), WIDEST_NAME);
	gtk_label_set_xalign(GTK_LABEL(name), 0);
	gtk_widget_set_hexpand(name, TRUE);
	/* A name in another script may be taller than the time beside it */
	gtk_widget_set_valign(name, GTK_ALIGN_BASELINE_CENTER);
	gtk_widget_set_valign(note, GTK_ALIGN_BASELINE_CENTER);
	gtk_widget_add_css_class(note, "dim-label");
	gtk_widget_set_visible(note, detail[0] != '\0');
	gtk_box_append(GTK_BOX(box), avatar);
	gtk_box_append(GTK_BOX(box), name);
	gtk_box_append(GTK_BOX(box), note);
	/* The button gets a target before its action, which GTK checks at once */
	gtk_actionable_set_action_target(GTK_ACTIONABLE(button), "(sss)", person->id, person->name, person->avatar);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.show-person");
	g_signal_connect(button, "clicked", G_CALLBACK(close_hover_card), NULL);
	return button;
}


static void add_show_all(GtkWidget *card, guint count, Question *question) {
	g_autofree char *text = g_strdup_printf(TEXT_SHOW_ALL_PEOPLE, count);
	GtkWidget *button = create_card_button(gtk_label_new(text));

	gtk_widget_add_css_class(button, "chat-section-more");
	g_signal_connect_data(button, "clicked", G_CALLBACK(click_show_all), question, free_question, 0);
	gtk_box_append(GTK_BOX(card), button);
}


static Question *create_question(Session *session, const char *event_id, const char *reaction) {
	Question *question = g_new(Question, 1);

	*question = (Question){session, g_strdup(event_id), g_strdup(reaction)};
	return question;
}


/* The last line names a person too, unless it has to list more than one */
static guint count_named(guint count) {
	return count > MOST_LINES ? MOST_LINES - 1 : count;
}


static void add_people(GtkWidget *card, GListModel *people, guint count, char *(*describe)(CrimsonRoom *person)) {
	for (guint index = 0; index < MIN(count, g_list_model_get_n_items(people)); index++) {
		g_autoptr(CrimsonRoom) person = g_list_model_get_item(people, index);
		g_autofree char *detail = describe ? describe(person) : g_strdup("");
		gtk_box_append(GTK_BOX(card), create_person_button(person, detail));
	}
}


GtkWidget *create_reactors_card(Session *session, const char *event_id, const char *reaction) {
	g_autoptr(GListModel) people = list_reactors(session, reaction);
	guint count = g_list_model_get_n_items(people);

	if (g_strcmp0(event_id, session->reactors_of) != 0 || count == 0)
		return NULL;
	GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	add_people(card, people, count_named(count), NULL);
	if (count > MOST_LINES)
		add_show_all(card, count, create_question(session, event_id, reaction));
	return card;
}


void ask_readers(Session *session, CrimsonMessage *message) {
	find_readers(session, message->event_id, MOST_LINES);
}


static void add_line(GtkWidget *card, const char *text, const char *look) {
	GtkWidget *line = gtk_label_new(text);

	gtk_label_set_xalign(GTK_LABEL(line), 0);
	gtk_widget_add_css_class(line, "hover-card-line");
	gtk_widget_add_css_class(line, look);
	gtk_box_append(GTK_BOX(card), line);
}


GtkWidget *create_readers_card(Session *session, CrimsonMessage *message) {
	guint count = session->readers_count;

	if (g_strcmp0(message->event_id, session->readers_of) != 0 || session->is_finding_readers)
		return NULL;
	GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	g_autofree char *moment = describe_moment(message->time);
	g_autofree char *sent = g_strdup_printf(TEXT_SENT_AT, moment);
	g_autofree char *seen = g_strdup_printf(TEXT_SEEN_BY, count);
	add_line(card, sent, "dim-label");
	if (count > 0)
		add_line(card, seen, "heading");
	add_people(card, G_LIST_MODEL(session->readers), count_named(count), describe_reading);
	if (count > MOST_LINES)
		add_show_all(card, count, create_question(session, message->event_id, NULL));
	return card;
}
