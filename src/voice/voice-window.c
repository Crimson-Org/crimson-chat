#include "common/widgets/loading.h"
#include "common/widgets/spacing.h"
#include "lang/en.h"
#include "voice/camera.h"
#include "voice/camera-setup.h"
#include "voice/camera-stage.h"
#include "voice/connection-button.h"
#include "voice/overlay.h"
#include "voice/screen.h"
#include "voice/sound-desk.h"
#include "voice/talk-key.h"
#include "voice/voice-guide.h"
#include "voice/voice-page.h"
#include "voice/voice-pair.h"
#include "voice/voice-person.h"
#include "voice/voice-setup.h"
#include "voice/voice-window.h"
#include "widgets/css-class.h"
#include "widgets/pill-button.h"
#include "widgets/questions.h"
#include "widgets/setting-rows.h"
#include "widgets/side-scroller.h"
#include "widgets/wrapped-label.h"

struct VoiceWindow {
	Session *session;
	AdwWindow *window;
	AdwNavigationView *view;
	Overlay *overlay;
	/* What the guide is for, or NULL */
	CrimsonRoom *awaited;
	/* The page of the voice chat while it shows, or NULL, with what is on it */
	AdwNavigationPage *page;
	GtkWidget *connection, *contents, *stage, *faces, *pair, *list, *people, *alone, *problem;
	GtkWidget *buttons, *mute, *camera, *screen, *leave, *cancel;
	AdwBanner *rights, *sharing;
	/* The switch for the sound of the screen, and what slides it in */
	GtkWidget *sound, *sound_place;
	/* The rows of `people` by user ID */
	GHashTable *rows;
	gboolean is_sounding, is_filming;
};


static void set_sounding(VoiceWindow *voice, gboolean is_sounding) {
	if (voice->is_sounding == is_sounding)
		return;
	voice->is_sounding = is_sounding;
	if (is_sounding) {
		open_sound(voice->session, MEDIA_MICROPHONE);
		open_sound(voice->session, MEDIA_SPEAKERS);
	} else {
		close_sound(MEDIA_MICROPHONE);
		close_sound(MEDIA_SPEAKERS);
	}
}


static void set_filming(VoiceWindow *voice, gboolean is_filming) {
	if (voice->is_filming == is_filming)
		return;
	voice->is_filming = is_filming;
	if (is_filming)
		open_camera(voice->session);
	else
		close_camera();
}


static Talker *find_talker(const Call *call, const char *user) {
	for (guint index = 0; index < call->talkers->len; index++) {
		Talker *talker = call->talkers->pdata[index];
		if (g_str_equal(talker->person->id, user))
			return talker;
	}
	return NULL;
}


static gboolean is_with_person(const Call *call) {
	return call->room && !is_among_many(call->room);
}


/* Each row stays as long as its person, since it may be unfolded */
static void show_people(VoiceWindow *voice) {
	const Call *call = &voice->session->call;
	GHashTableIter iter;
	gpointer user, row;

	g_hash_table_iter_init(&iter, voice->rows);
	while (g_hash_table_iter_next(&iter, &user, &row)) {
		if (find_talker(call, user))
			continue;
		gtk_box_remove(GTK_BOX(voice->faces), find_voice_face(row));
		gtk_list_box_remove(GTK_LIST_BOX(voice->people), row);
		g_hash_table_iter_remove(&iter);
	}
	for (guint index = 0; index < call->talkers->len; index++) {
		const Talker *talker = call->talkers->pdata[index];
		GtkWidget *known = g_hash_table_lookup(voice->rows, talker->person->id);
		if (known) {
			show_voice_person(known, talker);
			continue;
		}
		GtkWidget *added = create_voice_person(voice->session, talker);
		g_hash_table_insert(voice->rows, g_strdup(talker->person->id), added);
		gtk_list_box_append(GTK_LIST_BOX(voice->people), added);
		gtk_box_append(GTK_BOX(voice->faces), find_voice_face(added));
	}
	show_cameras(CRIMSON_CAMERA_STAGE(voice->stage));
	gtk_widget_set_visible(voice->pair, is_with_person(call) && !gtk_widget_get_visible(voice->stage));
	if (gtk_widget_get_visible(voice->pair))
		show_voice_pair(voice->pair);
	gtk_widget_set_visible(voice->list, !is_with_person(call) && !gtk_widget_get_visible(voice->stage));
	gtk_widget_set_visible(voice->people, call->talkers->len > 0);
	gtk_widget_set_visible(voice->alone, call->state == CALL_CONNECTED && call->talkers->len <= 1);
}


static void follow_mute(GtkToggleButton *button, VoiceWindow *voice) {
	gboolean is_muted = gtk_toggle_button_get_active(button);

	if (is_muted != voice->session->call.is_muted)
		mute_call(voice->session, is_muted);
}


static void turn_on_camera(GtkButton *button, VoiceWindow *voice) {
	set_on_camera(voice->session, TRUE);
	adw_navigation_view_pop_to_page(voice->view, voice->page);
}


static void open_camera_page(VoiceWindow *voice) {
	AdwNavigationPage *page = create_camera_page(voice->session, G_CALLBACK(turn_on_camera), voice);

	adw_window_title_set_subtitle(find_voice_title(page), voice->session->call.room->name);
	adw_navigation_view_push(voice->view, page);
}


static void follow_camera_button(GtkToggleButton *button, VoiceWindow *voice) {
	gboolean is_on = gtk_toggle_button_get_active(button);

	if (is_on == voice->session->call.is_on_camera)
		return;
	if (is_on && needs_camera_page()) {
		gtk_toggle_button_set_active(button, FALSE);
		open_camera_page(voice);
		return;
	}
	set_on_camera(voice->session, is_on);
}


static void follow_screen_button(GtkToggleButton *button, VoiceWindow *voice) {
	gboolean is_on = gtk_toggle_button_get_active(button);

	if (is_on == is_sharing_screen())
		return;
	if (is_on)
		share_screen(GTK_WINDOW(voice->window));
	else
		stop_screen();
}


static void click_stop_sharing(AdwBanner *banner, VoiceWindow *voice) {
	stop_screen();
}


static void follow_sound_switch(AdwSwitchRow *row, GParamSpec *spec, VoiceWindow *voice) {
	gboolean is_on = adw_switch_row_get_active(row);

	if (is_on != is_screen_heard())
		share_screen_sound(is_on);
}


static void click_leave(GtkButton *button, VoiceWindow *voice) {
	leave_call(voice->session);
}


static void try_again(GtkButton *button, VoiceWindow *voice) {
	g_autoptr(CrimsonRoom) room = g_object_ref(voice->session->call.room);

	join_call(voice->session, room);
}


static void let_all_talk(AdwBanner *banner, VoiceWindow *voice) {
	adw_banner_set_revealed(banner, FALSE);
	set_right(voice->session, voice->session->call.room->id, "talk", ROLE_MEMBER);
}


static GtkWidget *create_list(VoiceWindow *voice) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE), *clamp = adw_clamp_new();
	GtkWidget *scroller = gtk_scrolled_window_new();

	voice->people = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(voice->people), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(voice->people, "boxed-list");
	voice->alone = create_wrapped_label(TEXT_NOBODY_ELSE);
	gtk_widget_add_css_class(voice->alone, "dim-label");
	gtk_box_append(GTK_BOX(box), voice->people);
	gtk_box_append(GTK_BOX(box), voice->alone);
	gtk_widget_set_margin_top(box, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(box, SPACING_NORMAL);
	gtk_widget_set_margin_start(box, SPACING_NORMAL);
	gtk_widget_set_margin_end(box, SPACING_NORMAL);
	adw_clamp_set_child(ADW_CLAMP(clamp), box);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), clamp);
	gtk_widget_set_vexpand(scroller, TRUE);
	return scroller;
}


static GtkWidget *create_stage(VoiceWindow *voice) {
	GtkAdjustment *place = gtk_adjustment_new(0, 0, 0, 0, 0, 0);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *scroller;

	voice->stage = create_camera_stage(voice->session);
	gtk_widget_add_css_class(voice->stage, "camera-stage");
	gtk_widget_set_vexpand(voice->stage, TRUE);
	voice->faces = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_halign(voice->faces, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(voice->faces, "voice-faces");
	scroller = create_side_scroller(voice->faces, place);
	turn_wheel_sideways(scroller, place);
	g_object_bind_property(voice->stage, "visible", box, "visible", G_BINDING_SYNC_CREATE);
	gtk_box_append(GTK_BOX(box), voice->stage);
	gtk_box_append(GTK_BOX(box), scroller);
	return box;
}


static GtkWidget *create_sound_switch(VoiceWindow *voice) {
	GtkWidget *list = gtk_list_box_new(), *clamp = adw_clamp_new();

	voice->sound = create_switch_row(TEXT_SHARE_SOUND, TEXT_SHARE_SOUND_DETAIL, FALSE);
	g_signal_connect(voice->sound, "notify::active", G_CALLBACK(follow_sound_switch), voice);
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(list, "boxed-list");
	gtk_list_box_append(GTK_LIST_BOX(list), voice->sound);
	gtk_widget_set_margin_top(list, SPACING_NORMAL);
	gtk_widget_set_margin_bottom(list, SPACING_NORMAL);
	gtk_widget_set_margin_start(list, SPACING_NORMAL);
	gtk_widget_set_margin_end(list, SPACING_NORMAL);
	adw_clamp_set_child(ADW_CLAMP(clamp), list);
	voice->sound_place = gtk_revealer_new();
	gtk_revealer_set_child(GTK_REVEALER(voice->sound_place), clamp);
	return voice->sound_place;
}


/* The people are a list, the two of a direct chat large in the middle, or a line of faces that leaves the place to what there
 * is to see */
static GtkWidget *create_people(VoiceWindow *voice) {
	GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	voice->rights = ADW_BANNER(adw_banner_new(TEXT_ONLY_SOME_TALK));
	adw_banner_set_button_label(voice->rights, TEXT_LET_ALL_TALK);
	g_signal_connect(voice->rights, "button-clicked", G_CALLBACK(let_all_talk), voice);
	voice->sharing = ADW_BANNER(adw_banner_new(TEXT_SHARING_SCREEN));
	adw_banner_set_button_label(voice->sharing, TEXT_STOP_SHARING);
	g_signal_connect(voice->sharing, "button-clicked", G_CALLBACK(click_stop_sharing), voice);
	voice->list = create_list(voice);
	voice->pair = create_voice_pair(voice->session);
	gtk_box_append(GTK_BOX(page), GTK_WIDGET(voice->sharing));
	gtk_box_append(GTK_BOX(page), create_sound_switch(voice));
	gtk_box_append(GTK_BOX(page), GTK_WIDGET(voice->rights));
	gtk_box_append(GTK_BOX(page), create_stage(voice));
	gtk_box_append(GTK_BOX(page), voice->pair);
	gtk_box_append(GTK_BOX(page), voice->list);
	return page;
}


static GtkWidget *create_problem(VoiceWindow *voice) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_LARGE);
	GtkWidget *button = create_pill_button(TEXT_TRY_AGAIN, "suggested-action");

	voice->problem = create_wrapped_label(NULL);
	gtk_box_append(GTK_BOX(box), voice->problem);
	gtk_box_append(GTK_BOX(box), button);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(box, SPACING_LARGE);
	gtk_widget_set_margin_end(box, SPACING_LARGE);
	g_signal_connect(button, "clicked", G_CALLBACK(try_again), voice);
	return box;
}


/* The sign of what the button does above its name, so several fit beside each other in every language */
static GtkWidget *set_up_call_button(GtkWidget *button, const char *icon, const char *text) {
	GtkWidget *sign = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING_TIGHT), *name = gtk_label_new(text);

	gtk_widget_add_css_class(name, "caption-heading");
	gtk_box_append(GTK_BOX(sign), gtk_image_new_from_icon_name(icon));
	gtk_box_append(GTK_BOX(sign), name);
	gtk_button_set_child(GTK_BUTTON(button), sign);
	gtk_widget_add_css_class(button, "call-button");
	return button;
}


static GtkWidget *create_buttons(VoiceWindow *voice) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	voice->mute = set_up_call_button(gtk_toggle_button_new(), "audio-input-microphone-symbolic", TEXT_MUTE);
	voice->camera = set_up_call_button(gtk_toggle_button_new(), "crimson-camera-symbolic", TEXT_CAMERA);
	voice->screen = set_up_call_button(gtk_toggle_button_new(), "crimson-screen-symbolic", TEXT_SCREEN);
	gtk_widget_set_tooltip_text(voice->screen, TEXT_SHARE_SCREEN);
	voice->leave = set_up_call_button(gtk_button_new(), "call-stop-symbolic", TEXT_LEAVE);
	voice->cancel = create_pill_button(TEXT_CANCEL, NULL);
	gtk_widget_add_css_class(voice->leave, "destructive-action");
	gtk_widget_add_css_class(voice->leave, "hang-up");
	g_signal_connect(voice->mute, "toggled", G_CALLBACK(follow_mute), voice);
	g_signal_connect(voice->camera, "toggled", G_CALLBACK(follow_camera_button), voice);
	g_signal_connect(voice->screen, "toggled", G_CALLBACK(follow_screen_button), voice);
	g_signal_connect(voice->leave, "clicked", G_CALLBACK(click_leave), voice);
	g_signal_connect(voice->cancel, "clicked", G_CALLBACK(click_leave), voice);
	gtk_box_append(GTK_BOX(box), voice->mute);
	gtk_box_append(GTK_BOX(box), voice->camera);
	gtk_box_append(GTK_BOX(box), voice->screen);
	gtk_box_append(GTK_BOX(box), voice->leave);
	gtk_box_append(GTK_BOX(box), voice->cancel);
	return box;
}


static void click_settings(GtkButton *button, VoiceWindow *voice) {
	GtkWidget *content = adw_preferences_page_new();
	AdwNavigationPage *page = create_voice_page(TEXT_SETTINGS, NULL, content, NULL);

	add_voice_groups(ADW_PREFERENCES_PAGE(content), voice->session);
	adw_window_title_set_subtitle(find_voice_title(page), voice->session->call.room->name);
	adw_navigation_view_push(voice->view, page);
}


static void create_call_page(VoiceWindow *voice) {
	GtkWidget *corner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING_SMALL);

	voice->connection = create_connection_button(voice->session);
	gtk_box_append(GTK_BOX(corner), create_icon_button("preferences-system-symbolic", TEXT_SETTINGS,
		G_CALLBACK(click_settings), voice));
	gtk_box_append(GTK_BOX(corner), voice->connection);
	g_hash_table_remove_all(voice->rows);
	voice->contents = gtk_stack_new();
	gtk_stack_add_named(GTK_STACK(voice->contents), create_loading_spinner(), "joining");
	gtk_stack_add_named(GTK_STACK(voice->contents), create_people(voice), "people");
	gtk_stack_add_named(GTK_STACK(voice->contents), create_problem(voice), "problem");
	voice->buttons = create_buttons(voice);
	voice->page = create_voice_page(TEXT_VOICE_CHAT, corner, voice->contents, voice->buttons);
	/* The guide before it has done its work */
	adw_navigation_page_set_can_pop(voice->page, FALSE);
	adw_navigation_view_push(voice->view, voice->page);
}


void show_call(VoiceWindow *voice) {
	const Call *call = &voice->session->call;

	/* The user picks another, or sees why this one does not start */
	gboolean needs_other_camera = call->is_on_camera && voice->is_filming && get_camera_state() == CAMERA_FAILED;

	if (needs_other_camera) {
		set_filming(voice, FALSE);
		set_on_camera(voice->session, FALSE);
		open_camera_page(voice);
		return;
	}
	set_sounding(voice, call->state != CALL_NONE);
	set_filming(voice, call->is_on_camera);
	if (call->state == CALL_NONE)
		stop_screen();
	follow_talk_key(voice->session);
	show_overlay(voice->overlay);
	if (!voice->page)
		return;
	/* It ended, so nothing of it is left to show */
	if (call->state == CALL_NONE && !call->problem) {
		gtk_widget_set_visible(GTK_WIDGET(voice->window), FALSE);
		return;
	}
	AdwWindowTitle *title = find_voice_title(voice->page);
	g_autofree char *state = describe_call(call);
	adw_window_title_set_title(title, call->room->name);
	adw_window_title_set_subtitle(title, state);
	gtk_window_set_title(GTK_WINDOW(voice->window), call->room->name);
	show_connection(voice->connection);
	gtk_stack_set_visible_child_name(GTK_STACK(voice->contents),
		call->problem ? "problem" : call->state == CALL_JOINING ? "joining" : "people");
	gtk_label_set_text(GTK_LABEL(voice->problem), call->problem ? call->problem : "");
	gtk_widget_set_visible(voice->buttons, !call->problem);
	gtk_widget_set_visible(voice->mute, call->state != CALL_JOINING);
	gtk_widget_set_visible(voice->camera, call->state != CALL_JOINING);
	gtk_widget_set_visible(voice->screen, call->state != CALL_JOINING && can_share_screen(voice->session));
	gtk_widget_set_visible(voice->leave, call->state != CALL_JOINING);
	gtk_widget_set_visible(voice->cancel, call->state == CALL_JOINING);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(voice->mute), call->is_muted);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(voice->camera), call->is_on_camera);
	gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(voice->screen), is_sharing_screen());
	adw_banner_set_revealed(voice->sharing, is_screen_seen());
	gtk_revealer_set_reveal_child(GTK_REVEALER(voice->sound_place), is_screen_seen());
	adw_switch_row_set_active(ADW_SWITCH_ROW(voice->sound), is_screen_heard());
	/* Its name stays, so the buttons beside it do not move */
	gtk_image_set_from_icon_name(GTK_IMAGE(gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(voice->mute)))),
		call->is_muted ? "crimson-muted-symbolic" : "audio-input-microphone-symbolic");
	gtk_widget_set_tooltip_text(voice->mute, call->is_muted ? TEXT_UNMUTE : TEXT_MUTE);
	if (!call->problem)
		show_people(voice);
}


static void start_call(VoiceWindow *voice, CrimsonRoom *room) {
	const Session *session = voice->session;

	if (voice->page)
		adw_navigation_view_pop_to_page(voice->view, voice->page);
	else
		create_call_page(voice);
	/* The session knows the rights in the open chat only */
	adw_banner_set_revealed(voice->rights,
		session->can_let_talk && !room->is_direct && g_strcmp0(session->open_room_id, room->id) == 0);
	join_call(voice->session, room);
}


static void finish_guide(gpointer data) {
	VoiceWindow *voice = data;
	g_autoptr(CrimsonRoom) room = g_steal_pointer(&voice->awaited);

	if (room)
		start_call(voice, room);
}


void present_voice_window(VoiceWindow *voice) {
	gtk_window_present(GTK_WINDOW(voice->window));
}


gboolean is_voice_window_shown(VoiceWindow *voice) {
	return gtk_widget_get_visible(GTK_WIDGET(voice->window));
}


static void enter_voice_chat(VoiceWindow *voice, CrimsonRoom *room) {
	if (!is_in_call(voice->session, room)) {
		if (needs_voice_guide()) {
			/* The guide takes the place of its page */
			leave_call(voice->session);
			g_set_object(&voice->awaited, room);
			voice->page = NULL;
			open_voice_guide(voice->view, voice->session, room, finish_guide, voice);
		} else {
			start_call(voice, room);
		}
	}
	present_voice_window(voice);
}


typedef struct {
	VoiceWindow *voice;
	CrimsonRoom *room;
} NextChat;


static void free_next_chat(gpointer data) {
	NextChat *next = data;

	g_object_unref(next->room);
	g_free(next);
}


static void enter_next_chat(const char *text, gpointer data) {
	const NextChat *next = data;

	enter_voice_chat(next->voice, next->room);
}


/* The other one of a direct chat would be left alone */
void open_voice_chat(VoiceWindow *voice, CrimsonRoom *room) {
	const Call *call = &voice->session->call;
	GtkWindow *active = gtk_application_get_active_window(gtk_window_get_application(GTK_WINDOW(voice->window)));

	if (call->state == CALL_NONE || !is_with_person(call) || is_in_call(voice->session, room)) {
		enter_voice_chat(voice, room);
		return;
	}
	g_autofree char *description = g_strdup_printf(TEXT_LEAVE_CALL_DESCRIPTION, call->room->name);
	const Question question = {.title = TEXT_LEAVE_CALL_TITLE, .description = description, .accept = TEXT_LEAVE};
	NextChat *next = g_new0(NextChat, 1);
	*next = (NextChat){voice, g_object_ref(room)};
	ask_question(GTK_WIDGET(active), &question, enter_next_chat, next, free_next_chat);
}


static gboolean close_voice_window(GtkWindow *window, VoiceWindow *voice) {
	g_clear_object(&voice->awaited);
	/* The user has read it */
	g_clear_pointer(&voice->session->call.problem, g_free);
	gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
	return GDK_EVENT_STOP;
}


VoiceWindow *create_voice_window(Session *session, GtkApplication *application) {
	const int WIDTH = 440, HEIGHT = 600, LEAST_WIDTH = 360, LEAST_HEIGHT = 300;
	VoiceWindow *voice = g_new0(VoiceWindow, 1);

	voice->session = session;
	voice->rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	voice->window = ADW_WINDOW(adw_window_new());
	voice->view = ADW_NAVIGATION_VIEW(adw_navigation_view_new());
	gtk_window_set_application(GTK_WINDOW(voice->window), application);
	gtk_window_set_title(GTK_WINDOW(voice->window), TEXT_VOICE_CHAT);
	gtk_window_set_default_size(GTK_WINDOW(voice->window), WIDTH, HEIGHT);
	gtk_widget_set_size_request(GTK_WIDGET(voice->window), LEAST_WIDTH, LEAST_HEIGHT);
	adw_window_set_content(voice->window, GTK_WIDGET(voice->view));
	voice->overlay = create_overlay(session);
	g_signal_connect(voice->window, "close-request", G_CALLBACK(close_voice_window), voice);
	return voice;
}


void withdraw_voice_window(VoiceWindow *voice) {
	leave_call(voice->session);
	set_sounding(voice, FALSE);
	gtk_widget_set_visible(GTK_WIDGET(voice->window), FALSE);
}
