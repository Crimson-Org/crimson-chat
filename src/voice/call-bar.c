#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "voice/call-bar.h"
#include "voice/screen.h"
#include "widgets/css-class.h"
#include "widgets/setting-rows.h"

typedef struct {
	Session *session;
	VoiceWindow *voice;
	GtkWidget *revealer, *button, *name, *state, *mute, *leave, *answer, *decline;
} CallBar;


static void click_mute(GtkButton *button, CallBar *bar) {
	mute_call(bar->session, !bar->session->call.is_muted);
}


static void click_leave(GtkButton *button, CallBar *bar) {
	leave_call(bar->session);
}


static void click_bar(GtkButton *button, CallBar *bar) {
	const Call *call = &bar->session->call;

	if (call->ring)
		gtk_widget_activate_action(GTK_WIDGET(button), "app.open-chat", "s", call->caller->id);
	else
		present_voice_window(bar->voice);
}


/* Nobody may forget what the others see, and the voice window tells it only while it is open */
static char *describe_state(const Call *call) {
	gboolean is_seen = call->state == CALL_CONNECTED, is_sharing = is_seen && is_screen_seen();
	gboolean is_on_camera = is_seen && call->is_on_camera;

	if (is_sharing || is_on_camera)
		return g_strdup(!is_on_camera ? TEXT_SHARING_NOW : is_sharing ? TEXT_SHARING_BOTH_NOW : TEXT_ON_CAMERA_NOW);
	return describe_call(call);
}


void show_call_bar(GtkWidget *revealer, gboolean is_wanted) {
	CallBar *bar = g_object_get_data(G_OBJECT(revealer), "call-bar");
	const Call *call = &bar->session->call;
	gboolean is_ringing = call->ring != NULL, has_call = is_ringing || call->state != CALL_NONE;

	/* The bar keeps its last state while it slides away */
	gtk_revealer_set_reveal_child(GTK_REVEALER(revealer), is_wanted && has_call);
	if (!has_call)
		return;
	gtk_label_set_text(GTK_LABEL(bar->name), is_ringing ? call->caller->name : call->room->name);
	g_autofree char *state = is_ringing ? g_strdup(TEXT_CALLS_YOU) : describe_state(call);
	gtk_label_set_text(GTK_LABEL(bar->state), state);
	gtk_widget_set_tooltip_text(bar->button, is_ringing ? TEXT_OPEN_CHAT : TEXT_SHOW_VOICE_CHAT);
	gtk_widget_set_visible(bar->mute, !is_ringing);
	gtk_widget_set_visible(bar->leave, !is_ringing);
	gtk_widget_set_visible(bar->answer, is_ringing);
	gtk_widget_set_visible(bar->decline, is_ringing);
	if (is_ringing) {
		gtk_actionable_set_action_target(GTK_ACTIONABLE(bar->answer), "s", call->caller->id);
		gtk_actionable_set_action_target(GTK_ACTIONABLE(bar->decline), "s", call->caller->id);
		return;
	}
	gtk_button_set_icon_name(GTK_BUTTON(bar->mute),
		call->is_muted ? "crimson-muted-symbolic" : "audio-input-microphone-symbolic");
	set_css_class(bar->mute, "error", call->is_muted);
	gtk_widget_set_tooltip_text(bar->mute, call->is_muted ? TEXT_UNMUTE : TEXT_MUTE);
}


static GtkWidget *create_line(const char *style) {
	GtkWidget *label = create_label(style);

	gtk_label_set_wrap(GTK_LABEL(label), FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	return label;
}


static GtkWidget *create_ring_button(const char *icon, const char *text, const char *action) {
	GtkWidget *button = gtk_button_new_from_icon_name(icon);

	gtk_widget_set_tooltip_text(button, text);
	gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
	gtk_actionable_set_action_target(GTK_ACTIONABLE(button), "s", "");
	gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
	return button;
}


static void show_as_end(GtkWidget *button) {
	gtk_widget_add_css_class(button, "destructive-action");
	gtk_widget_add_css_class(button, "hang-up");
}


GtkWidget *create_call_bar(Session *session, VoiceWindow *voice) {
	CallBar *bar = g_new0(CallBar, 1);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);
	GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	*bar = (CallBar){.session = session, .voice = voice};
	bar->name = create_line("heading");
	bar->state = create_line("dim-label");
	bar->mute = create_icon_button("audio-input-microphone-symbolic", TEXT_MUTE, G_CALLBACK(click_mute), bar);
	bar->leave = create_icon_button("call-stop-symbolic", TEXT_LEAVE, G_CALLBACK(click_leave), bar);
	bar->answer = create_ring_button("call-start-symbolic", TEXT_ANSWER, "app.answer-call");
	bar->decline = create_ring_button("call-stop-symbolic", TEXT_DECLINE, "app.decline-call");
	gtk_widget_remove_css_class(bar->leave, "flat");
	show_as_end(bar->leave);
	show_as_end(bar->decline);
	gtk_widget_add_css_class(bar->answer, "answer");
	gtk_box_append(GTK_BOX(texts), bar->name);
	gtk_box_append(GTK_BOX(texts), bar->state);
	bar->button = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(bar->button), texts);
	gtk_widget_set_hexpand(bar->button, TRUE);
	gtk_widget_add_css_class(bar->button, "flat");
	g_signal_connect(bar->button, "clicked", G_CALLBACK(click_bar), bar);
	gtk_box_append(GTK_BOX(box), bar->button);
	gtk_box_append(GTK_BOX(box), bar->mute);
	gtk_box_append(GTK_BOX(box), bar->leave);
	/* Answer is not where Leave comes, which a second click would hit */
	gtk_box_append(GTK_BOX(box), bar->answer);
	gtk_box_append(GTK_BOX(box), bar->decline);
	gtk_widget_add_css_class(box, "voice-strip");
	bar->revealer = gtk_revealer_new();
	gtk_revealer_set_child(GTK_REVEALER(bar->revealer), box);
	g_object_set_data_full(G_OBJECT(bar->revealer), "call-bar", bar, g_free);
	return bar->revealer;
}
