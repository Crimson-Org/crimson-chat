#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "rooms/room-card.h"
#include "widgets/css-class.h"

#define AVATAR_SIZE 112
#define COMPACT_AVATAR_SIZE 96
#define ABOUT_LINES 6
#define COMPACT_ABOUT_LINES 4


static GtkLabel *create_fact(const char *css_class) {
	GtkWidget *label = gtk_label_new(NULL);

	gtk_widget_add_css_class(label, "room-fact");
	if (css_class)
		gtk_widget_add_css_class(label, css_class);
	return GTK_LABEL(label);
}


/* The lock says the same as the words beside it, and the pill is there only with it */
static GtkWidget *create_encryption_fact(RoomCard *card) {
	GtkWidget *fact = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	card->lock = gtk_image_new();
	card->encryption = GTK_LABEL(gtk_label_new(NULL));
	gtk_box_append(GTK_BOX(fact), card->lock);
	gtk_box_append(GTK_BOX(fact), GTK_WIDGET(card->encryption));
	gtk_widget_add_css_class(fact, "room-fact");
	g_object_bind_property(card->lock, "visible", fact, "visible", G_BINDING_SYNC_CREATE);
	return fact;
}


/* The user ID of a person, which copies a link to them */
static GtkWidget *create_address_button(RoomCard *card) {
	GtkWidget *button = gtk_button_new();
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	card->address = GTK_LABEL(gtk_label_new(NULL));
	gtk_label_set_wrap(card->address, TRUE);
	gtk_label_set_wrap_mode(card->address, PANGO_WRAP_WORD_CHAR);
	gtk_label_set_justify(card->address, GTK_JUSTIFY_CENTER);
	gtk_box_append(GTK_BOX(content), GTK_WIDGET(card->address));
	gtk_box_append(GTK_BOX(content), gtk_image_new_from_icon_name("crimson-link-symbolic"));
	gtk_button_set_child(GTK_BUTTON(button), content);
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "card-address");
	gtk_widget_set_halign(button, GTK_ALIGN_CENTER);
	gtk_widget_set_tooltip_text(button, TEXT_COPY_LINK);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(button), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "win.copy-link");
	return button;
}


void set_card_compact(RoomCard *card, gboolean is_compact) {
	const char *title_classes[] = {is_compact ? "title-2" : "title-1", NULL};

	gtk_box_set_spacing(GTK_BOX(card->box), is_compact ? SPACING_NORMAL : SPACING_LARGE);
	adw_avatar_set_size(ADW_AVATAR(gtk_button_get_child(GTK_BUTTON(card->picture_button))), is_compact ? COMPACT_AVATAR_SIZE : AVATAR_SIZE);
	gtk_widget_set_css_classes(GTK_WIDGET(card->title), title_classes);
	crimson_folded_text_set_lines(card->about, is_compact ? COMPACT_ABOUT_LINES : ABOUT_LINES);
}


void create_room_card(RoomCard *card, gboolean is_compact) {
	card->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	card->picture_button = create_avatar_button(AVATAR_SIZE);
	card->title = GTK_LABEL(gtk_label_new(NULL));
	card->server = GTK_LABEL(gtk_label_new(NULL));
	gtk_label_set_wrap(card->server, TRUE);
	gtk_label_set_wrap_mode(card->server, PANGO_WRAP_WORD_CHAR);
	gtk_label_set_justify(card->server, GTK_JUSTIFY_CENTER);
	gtk_widget_add_css_class(GTK_WIDGET(card->server), "dim-label");
	GtkWidget *name = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append(GTK_BOX(name), GTK_WIDGET(card->title));
	gtk_box_append(GTK_BOX(name), GTK_WIDGET(card->server));
	card->address_button = create_address_button(card);
	card->kind = create_fact("kind");
	card->members = create_fact(NULL);
	card->facts = adw_wrap_box_new();
	adw_wrap_box_set_align(ADW_WRAP_BOX(card->facts), 0.5);
	adw_wrap_box_set_child_spacing(ADW_WRAP_BOX(card->facts), SPACING_NORMAL);
	adw_wrap_box_set_line_spacing(ADW_WRAP_BOX(card->facts), SPACING_NORMAL);
	card->about = CRIMSON_FOLDED_TEXT(crimson_folded_text_new());
	gtk_label_set_wrap(card->title, TRUE);
	gtk_label_set_justify(card->title, GTK_JUSTIFY_CENTER);
	adw_wrap_box_append(ADW_WRAP_BOX(card->facts), GTK_WIDGET(card->kind));
	adw_wrap_box_append(ADW_WRAP_BOX(card->facts), GTK_WIDGET(card->members));
	adw_wrap_box_append(ADW_WRAP_BOX(card->facts), create_encryption_fact(card));
	gtk_widget_add_css_class(GTK_WIDGET(card->about), "room-about");
	gtk_box_append(GTK_BOX(card->box), card->picture_button);
	gtk_box_append(GTK_BOX(card->box), name);
	gtk_box_append(GTK_BOX(card->box), card->address_button);
	gtk_box_append(GTK_BOX(card->box), card->facts);
	gtk_box_append(GTK_BOX(card->box), GTK_WIDGET(card->about));
	set_card_compact(card, is_compact);
}


/* A person has no kind or members to show, and only those in a chat are told who is */
void show_room_card(RoomCard *card, CrimsonRoom *room, const char *note) {
	g_autofree char *members = describe_members(room);
	const char *about = note ? note : room->about;

	show_avatar_button(card->picture_button, room->name, room->avatar);
	gtk_label_set_text(card->title, room->name);
	gtk_label_set_text(card->server, room->server);
	gtk_widget_set_visible(GTK_WIDGET(card->server), room->server[0] != '\0');
	gtk_label_set_text(card->address, room->id);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(card->address_button), "s", room->id);
	gtk_widget_set_visible(card->address_button, room->is_person);
	gtk_label_set_text(card->kind, describe_kind(room));
	gtk_label_set_text(card->members, members);
	gtk_widget_set_visible(card->facts, !room->is_person && !room->is_invite && !room->is_asked);
	gtk_widget_set_visible(GTK_WIDGET(card->members), !room->is_direct);
	gtk_image_set_from_icon_name(GTK_IMAGE(card->lock), room->is_encrypted ? "crimson-encrypted-symbolic" : "crimson-plain-symbolic");
	gtk_widget_set_visible(card->lock, (room->is_encrypted || room->is_plain) && !room->is_space);
	gtk_label_set_text(card->encryption, describe_encryption(room));
	crimson_folded_text_set_markup(card->about, about);
	gtk_widget_set_visible(GTK_WIDGET(card->about), *about != '\0');
	set_css_class(card->box, "space", room->is_space);
}
