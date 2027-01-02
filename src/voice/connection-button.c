#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "session/fields.h"
#include "voice/connection-button.h"
#include "widgets/css-class.h"

/* A name and what was measured beside it, or the name of a person above theirs */
typedef struct {
	GtkWidget *name, *value;
} Line;

typedef struct {
	Session *session;
	GtkWidget *button, *quality, *grid;
	/* Of Line, where those past `used` wait hidden until there is more to tell again */
	GArray *lines;
	guint used;
} ConnectionButton;


static void free_connection_button(gpointer data) {
	ConnectionButton *connection = data;

	g_array_unref(connection->lines);
	g_free(connection);
}


static GtkWidget *create_cell(ConnectionButton *connection, int column) {
	GtkWidget *cell = gtk_label_new(NULL);

	gtk_label_set_xalign(GTK_LABEL(cell), 0);
	gtk_label_set_yalign(GTK_LABEL(cell), 0);
	gtk_label_set_wrap(GTK_LABEL(cell), TRUE);
	gtk_grid_attach(GTK_GRID(connection->grid), cell, column, connection->lines->len, 1, 1);
	return cell;
}


static void add_line(ConnectionButton *connection, const char *name, const char *value) {
	if (connection->used == connection->lines->len) {
		Line added = {create_cell(connection, 0), create_cell(connection, 1)};
		gtk_widget_set_hexpand(added.value, TRUE);
		gtk_widget_add_css_class(added.value, "numeric");
		g_array_append_val(connection->lines, added);
	}
	Line *line = &g_array_index(connection->lines, Line, connection->used++);
	gtk_label_set_text(GTK_LABEL(line->name), name);
	gtk_label_set_text(GTK_LABEL(line->value), value);
	gtk_widget_set_visible(line->name, TRUE);
	gtk_widget_set_visible(line->value, TRUE);
	set_css_class(line->name, "person", !value);
	set_css_class(line->name, "dim-label", value != NULL);
}


static char *describe_speed(double bits) {
	const double KILO = 1000, MEGA = 1000 * KILO;

	return bits < MEGA ? g_strdup_printf(TEXT_KILOBITS, bits / KILO) : g_strdup_printf(TEXT_MEGABITS, bits / MEGA);
}


static void add_flow(ConnectionButton *connection, GVariantDict *details, const char *name, const char *key) {
	g_autoptr(GVariant) fields = g_variant_dict_lookup_value(details, key, G_VARIANT_TYPE_VARDICT);
	g_auto(GVariantDict) flow = G_VARIANT_DICT_INIT(fields);
	g_autofree char *speed = describe_speed(read_real(&flow, "bits"));
	g_autofree char *value = g_strdup_printf(TEXT_SPEED_AND_LOST, speed, read_real(&flow, "lost") * 100);

	add_line(connection, name, value);
}


static void add_sound(ConnectionButton *connection, GVariantDict *passage, const char *name) {
	g_autofree char *speed = describe_speed(read_real(passage, "bits"));
	double gaps = 0;
	gboolean has_gaps = g_variant_dict_lookup(passage, "gaps", "d", &gaps);
	g_autofree char *value = has_gaps ? g_strdup_printf(TEXT_SPEED_AND_GAPS, speed, gaps * 100) : g_strdup(speed);

	add_line(connection, name, value);
}


static void add_pictures(ConnectionButton *connection, GVariantDict *passage, const char *name) {
	gint64 width = read_number(passage, "width"), height = read_number(passage, "height");
	g_autofree char *limit = read_text(passage, "limit"), *speed = describe_speed(read_real(passage, "bits"));
	g_autofree char *value = width ? g_strdup_printf(TEXT_PICTURES_AND_SPEED, (int)width, (int)height,
		read_real(passage, "pictures"), speed) : g_strdup(TEXT_NOBODY_WATCHES);

	add_line(connection, name, value);
	if (limit[0])
		add_line(connection, "", g_str_equal(limit, "computer") ? TEXT_LIMITED_BY_COMPUTER : TEXT_LIMITED_BY_INTERNET);
}


static void add_passage(ConnectionButton *connection, GVariantDict *passage) {
	g_autofree char *scene = read_text(passage, "scene");

	if (g_str_equal(scene, "voice"))
		add_sound(connection, passage, TEXT_VOICE);
	else if (g_str_equal(scene, "screen-sound"))
		add_sound(connection, passage, TEXT_SCREEN_SOUND);
	else
		add_pictures(connection, passage, g_str_equal(scene, "camera") ? TEXT_CAMERA : TEXT_SCREEN);
}


static void add_person(ConnectionButton *connection, const Talker *talker, GVariant *passages) {
	gboolean is_named = FALSE;

	for (gsize index = 0; index < g_variant_n_children(passages); index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(passages, index);
		g_autoptr(GVariant) fields = g_variant_get_variant(boxed);
		g_auto(GVariantDict) passage = G_VARIANT_DICT_INIT(fields);
		g_autofree char *user = read_text(&passage, "user");
		if (!g_str_equal(user, talker->person->id))
			continue;
		if (!is_named)
			add_line(connection, talker->is_own ? TEXT_YOU : talker->person->name, NULL);
		is_named = TRUE;
		add_passage(connection, &passage);
	}
}


static void show_details(ConnectionButton *connection) {
	const Call *call = &connection->session->call;
	g_auto(GVariantDict) details = G_VARIANT_DICT_INIT(call->details);
	g_autoptr(GVariant) passages = g_variant_dict_lookup_value(&details, "passages", G_VARIANT_TYPE("av"));
	double delay = 0;

	connection->used = 0;
	if (passages) {
		g_autofree char *server = read_text(&details, "server");
		add_line(connection, TEXT_SERVER, server);
		if (g_variant_dict_lookup(&details, "delay", "d", &delay)) {
			g_autofree char *time = g_strdup_printf(TEXT_MILLISECONDS, delay);
			add_line(connection, TEXT_DELAY, time);
		}
		add_flow(connection, &details, TEXT_SENT_NOW, "sent");
		add_flow(connection, &details, TEXT_RECEIVED_NOW, "received");
		for (guint index = 0; index < call->talkers->len; index++)
			add_person(connection, call->talkers->pdata[index], passages);
	}
	for (guint index = connection->used; index < connection->lines->len; index++) {
		const Line *line = &g_array_index(connection->lines, Line, index);
		gtk_widget_set_visible(line->name, FALSE);
		gtk_widget_set_visible(line->value, FALSE);
	}
}


void show_connection(GtkWidget *button) {
	static const char *const ICONS[] = {
		[QUALITY_LOST] = "crimson-signal-none-symbolic",
		[QUALITY_POOR] = "crimson-signal-weak-symbolic",
		[QUALITY_GOOD] = "crimson-signal-good-symbolic",
		[QUALITY_EXCELLENT] = "crimson-signal-excellent-symbolic",
	};
	ConnectionButton *connection = g_object_get_data(G_OBJECT(button), "connection");
	const Call *call = &connection->session->call;
	Quality quality = find_own_quality(call);
	const char *text = call->state == CALL_RECONNECTING ? TEXT_RECONNECTING
		: quality > QUALITY_POOR ? TEXT_GOOD_CONNECTION : TEXT_POOR_CONNECTION;

	gtk_widget_set_visible(button, call->state > CALL_JOINING);
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(button), ICONS[quality]);
	set_css_class(button, "warning", quality == QUALITY_POOR);
	set_css_class(button, "error", quality == QUALITY_LOST);
	gtk_widget_set_tooltip_text(button, text);
	gtk_label_set_text(GTK_LABEL(connection->quality), text);
	if (gtk_menu_button_get_active(GTK_MENU_BUTTON(button)))
		show_details(connection);
}


static void follow_open(GtkMenuButton *button, GParamSpec *spec, ConnectionButton *connection) {
	if (gtk_menu_button_get_active(button))
		show_details(connection);
}


GtkWidget *create_connection_button(Session *session) {
	const int WIDTH = 350, MOST_HEIGHT = 480;
	ConnectionButton *connection = g_new0(ConnectionButton, 1);
	GtkWidget *popover = gtk_popover_new(), *scroller = gtk_scrolled_window_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_NORMAL);

	*connection = (ConnectionButton){.session = session, .button = gtk_menu_button_new(), .quality = gtk_label_new(NULL),
		.grid = gtk_grid_new(), .lines = g_array_new(FALSE, FALSE, sizeof(Line))};
	gtk_label_set_xalign(GTK_LABEL(connection->quality), 0);
	gtk_label_set_wrap(GTK_LABEL(connection->quality), TRUE);
	gtk_widget_add_css_class(connection->quality, "heading");
	gtk_grid_set_column_spacing(GTK_GRID(connection->grid), SPACING_NORMAL);
	gtk_grid_set_row_spacing(GTK_GRID(connection->grid), SPACING_TIGHT);
	gtk_widget_add_css_class(connection->grid, "connection-details");
	gtk_box_append(GTK_BOX(box), connection->quality);
	gtk_box_append(GTK_BOX(box), connection->grid);
	gtk_widget_set_margin_top(box, SPACING_SMALL);
	gtk_widget_set_margin_bottom(box, SPACING_SMALL);
	gtk_widget_set_margin_start(box, SPACING_SMALL);
	gtk_widget_set_margin_end(box, SPACING_SMALL);
	gtk_widget_set_size_request(box, WIDTH, -1);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), TRUE);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroller), MOST_HEIGHT);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), box);
	gtk_popover_set_child(GTK_POPOVER(popover), scroller);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(connection->button), popover);
	gtk_widget_set_valign(connection->button, GTK_ALIGN_CENTER);
	g_signal_connect(connection->button, "notify::active", G_CALLBACK(follow_open), connection);
	g_object_set_data_full(G_OBJECT(connection->button), "connection", connection, free_connection_button);
	show_connection(connection->button);
	return connection->button;
}
