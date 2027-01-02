#include <adwaita.h>

#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "media/avatars.h"
#include "voice/voice-strip.h"

typedef struct {
	Session *session;
	GtkWidget *faces[5], *text, *join;
} VoiceStrip;


static void show_faces(VoiceStrip *strip, GPtrArray *talkers) {
	for (guint index = 0; index < G_N_ELEMENTS(strip->faces); index++) {
		gtk_widget_set_visible(strip->faces[index], index < talkers->len);
		if (index < talkers->len)
			show_room_avatar(ADW_AVATAR(strip->faces[index]), talkers->pdata[index]);
	}
}


const char *find_talk_hurdle(const Session *session) {
	if (!session->call.is_offered)
		return TEXT_NO_VOICE_SERVER;
	if (!session->can_talk)
		return TEXT_ONLY_SOME_TALK;
	return must_confirm_device(session) ? TEXT_CONFIRM_TO_TALK : NULL;
}


static char *name_talkers(GPtrArray *people) {
	CrimsonRoom *const *talkers = (CrimsonRoom *const *)people->pdata;
	guint others = people->len - 1;

	if (others == 0)
		return g_strdup_printf(TEXT_ONE_TALKS, talkers[0]->name);
	if (others == 1)
		return g_strdup_printf(TEXT_TWO_TALK, talkers[0]->name, talkers[1]->name);
	return g_strdup_printf(TEXT_MANY_TALK(others), talkers[0]->name, others);
}


/* The user is in there with another device, or only just left */
static GPtrArray *list_others(Session *session, CrimsonRoom *room) {
	GPtrArray *others = g_ptr_array_new();

	for (guint index = 0; room && room->talkers && index < room->talkers->len; index++) {
		if (!is_yourself(session, room->talkers->pdata[index]))
			g_ptr_array_add(others, room->talkers->pdata[index]);
	}
	return others;
}


void show_voice_strip(GtkWidget *revealer, CrimsonRoom *room) {
	VoiceStrip *strip = g_object_get_data(G_OBJECT(revealer), "voice-strip");
	const char *hurdle = find_talk_hurdle(strip->session);
	g_autoptr(GPtrArray) others = list_others(strip->session, room);
	gboolean is_shown = others->len > 0 && !is_in_call(strip->session, room);

	gtk_revealer_set_reveal_child(GTK_REVEALER(revealer), is_shown);
	if (!is_shown)
		return;
	g_autofree char *names = name_talkers(others);
	show_faces(strip, others);
	gtk_label_set_text(GTK_LABEL(strip->text), hurdle ? hurdle : names);
	gtk_widget_set_visible(strip->join, !hurdle);
}


GtkWidget *create_voice_strip(Session *session) {
	const int AVATAR_SIZE = 24;
	VoiceStrip *strip = g_new0(VoiceStrip, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_NORMAL), *revealer = gtk_revealer_new();
	GtkWidget *faces = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_TIGHT);

	strip->session = session;
	for (guint index = 0; index < G_N_ELEMENTS(strip->faces); index++) {
		strip->faces[index] = adw_avatar_new(AVATAR_SIZE, NULL, TRUE);
		gtk_box_append(GTK_BOX(faces), strip->faces[index]);
	}
	strip->text = create_label("message-reply-text");
	gtk_widget_set_hexpand(strip->text, TRUE);
	strip->join = gtk_button_new_with_label(TEXT_JOIN);
	gtk_widget_add_css_class(strip->join, "suggested-action");
	gtk_widget_set_valign(strip->join, GTK_ALIGN_CENTER);
	gtk_actionable_set_action_name(GTK_ACTIONABLE(strip->join), "win.voice-chat");
	gtk_box_append(GTK_BOX(box), faces);
	gtk_box_append(GTK_BOX(box), strip->text);
	gtk_box_append(GTK_BOX(box), strip->join);
	gtk_widget_add_css_class(box, "voice-strip");
	gtk_revealer_set_child(GTK_REVEALER(revealer), box);
	g_object_set_data_full(G_OBJECT(revealer), "voice-strip", strip, g_free);
	return revealer;
}
