#include "common/widgets/spacing.h"
#include "conversation/labels.h"
#include "lang/en.h"
#include "session/engine.h"
#include "voice/camera.h"
#include "voice/camera-setup.h"
#include "voice/sound-desk.h"
#include "voice/media-devices.h"
#include "voice/sound-test.h"
#include "voice/talk-key.h"
#include "voice/voice-setup.h"
#include "widgets/css-class.h"
#include "widgets/setting-rows.h"
#include "widgets/whole-names.h"

/* A list of devices, with the name of the one that it shows */
typedef struct {
	MediaDeviceKind kind;
	char *shown;
} DeviceRow;

typedef struct {
	Session *session;
	GtkWidget *row, *record_button, *play_button;
	/* What the row shows, where the length is in seconds */
	SoundTestStage stage;
	gint64 length;
	/* Other rows show the same test, and only the one that started it ends its sound */
	gboolean has_speakers;
} TestRow;

/* What opens the microphone, and the one of the two other rows that goes with it */
typedef struct {
	Session *session;
	GtkWidget *group, *limit, *key;
} TalkRows;

typedef struct {
	GtkWidget *name, *button;
} KeyRow;

/* How loud the user is, in decibels, as the slider shows it, and when that was, in microseconds */
typedef struct {
	Session *session;
	double shown;
	gint64 time;
} Meter;


static void free_device_row(gpointer data) {
	DeviceRow *listed = data;

	g_free(listed->shown);
	g_free(listed);
}


static char *name_device(CrimsonMediaDevice *device) {
	return device ? g_strdup(device->title) : NULL;
}


/* Also after a device came or went */
static void show_device(AdwComboRow *row) {
	const char *const MISSING[MEDIA_KINDS] = {
		[MEDIA_MICROPHONE] = TEXT_NO_MICROPHONE,
		[MEDIA_SPEAKERS] = TEXT_NO_SPEAKERS,
		[MEDIA_CAMERA] = TEXT_NO_CAMERA,
	};
	DeviceRow *listed = g_object_get_data(G_OBJECT(row), "device");
	guint place = find_media_place(listed->kind, get_preferences()->media_devices[listed->kind]);
	g_autoptr(CrimsonMediaDevice) device = g_list_model_get_item(adw_combo_row_get_model(row), place);

	g_free(listed->shown);
	listed->shown = g_strdup(device->name);
	adw_combo_row_set_selected(row, place);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), has_media_device(listed->kind) ? device->title : MISSING[listed->kind]);
}


static void follow_device(AdwComboRow *row, GParamSpec *spec, DeviceRow *listed) {
	CrimsonMediaDevice *device = adw_combo_row_get_selected_item(row);
	gboolean is_gone = find_media_place(listed->kind, listed->shown) == 0 && !g_str_equal(listed->shown, MEDIA_OF_COMPUTER);
	char **picked = &get_preferences()->media_devices[listed->kind];

	/* GTK picks another by itself when the one that shows is unplugged, which the user did not ask for */
	if (!device || is_gone || g_str_equal(device->name, listed->shown))
		return;
	g_free(listed->shown);
	listed->shown = g_strdup(device->name);
	g_free(*picked);
	*picked = g_strdup(device->name);
	save_preferences();
	if (listed->kind == MEDIA_CAMERA)
		move_camera();
	else
		move_sound(listed->kind);
}


GtkWidget *create_device_row(const char *title, MediaDeviceKind kind) {
	GtkWidget *row = adw_combo_row_new();
	GListModel *devices = get_media_devices(kind);
	g_autoptr(GtkExpression) name = gtk_cclosure_expression_new(G_TYPE_STRING, NULL, 0, NULL, G_CALLBACK(name_device), NULL,
		NULL);
	DeviceRow *listed = g_new0(DeviceRow, 1);

	listed->kind = kind;
	g_object_set_data_full(G_OBJECT(row), "device", listed, free_device_row);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
	adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	/* A name is often too long for the end of the row */
	adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(row), TRUE);
	adw_combo_row_set_expression(ADW_COMBO_ROW(row), name);
	show_whole_names(ADW_COMBO_ROW(row));
	adw_combo_row_set_model(ADW_COMBO_ROW(row), devices);
	show_device(ADW_COMBO_ROW(row));
	g_signal_connect(row, "notify::selected-item", G_CALLBACK(follow_device), listed);
	g_signal_connect_object(devices, "items-changed", G_CALLBACK(show_device), row, G_CONNECT_SWAPPED);
	return row;
}


static void open_microphone(GtkWidget *widget, Session *session) {
	open_sound(session, MEDIA_MICROPHONE);
}


static void close_microphone(GtkWidget *widget, gpointer data) {
	close_sound(MEDIA_MICROPHONE);
}


/* It is open before the user needs it, since some take a moment to start */
static void keep_microphone_open(GtkWidget *widget, Session *session) {
	g_signal_connect(widget, "map", G_CALLBACK(open_microphone), session);
	g_signal_connect(widget, "unmap", G_CALLBACK(close_microphone), NULL);
}


/* Shows how loud the user is inside the slider, where the handle is the limit. Each sound shows at once and then fades,
 * since a voice jumps up and down faster than anyone can see */
static gboolean show_loudness(GtkWidget *slider, GdkFrameClock *clock, gpointer data) {
	const double FADE_PER_SECOND = 60;
	Meter *meter = data;
	gint64 now = gdk_frame_clock_get_frame_time(clock);
	double faded = meter->shown - FADE_PER_SECOND * (double)(now - meter->time) / G_USEC_PER_SEC;

	meter->shown = CLAMP(voice_get_loudness(meter->session->engine, NULL), MAX(faded, LEAST_TALK_LIMIT), MOST_TALK_LIMIT);
	meter->time = now;
	gtk_range_set_fill_level(GTK_RANGE(slider), meter->shown);
	/* GTK 4.24 draws the new level only once the handle moves too */
	gtk_widget_queue_allocate(gtk_widget_get_first_child(slider));
	set_css_class(slider, "heard", meter->shown >= get_preferences()->talk_limit);
	return G_SOURCE_CONTINUE;
}


/* Each button also ends what it started */
static void show_way(GtkWidget *button, gboolean is_running, const char *icon, const char *text) {
	gtk_button_set_icon_name(GTK_BUTTON(button), is_running ? "media-playback-stop-symbolic" : icon);
	gtk_widget_set_tooltip_text(button, is_running ? TEXT_STOP : text);
}


static void set_speakers(TestRow *test, gboolean is_open) {
	if (test->has_speakers == is_open)
		return;
	test->has_speakers = is_open;
	if (is_open)
		open_sound(test->session, MEDIA_SPEAKERS);
	else
		close_sound(MEDIA_SPEAKERS);
}


static void show_test(TestRow *test) {
	gboolean is_recording = test->stage == SOUND_TEST_RECORDING, is_playing = test->stage == SOUND_TEST_PLAYING;
	g_autofree char *length = describe_length(test->length * 1000);

	adw_action_row_set_subtitle(ADW_ACTION_ROW(test->row), is_recording || is_playing ? length : TEXT_SOUND_TEST_DETAIL);
	show_way(test->record_button, is_recording, "media-record-symbolic", TEXT_RECORD_TEST);
	show_way(test->play_button, is_playing, "media-playback-start-symbolic", TEXT_PLAY);
	set_css_class(test->record_button, "destructive-action", is_recording);
	gtk_widget_set_sensitive(test->record_button, !is_playing);
	gtk_widget_set_sensitive(test->play_button, test->stage == SOUND_TEST_READY || is_playing);
}


/* The threads of the sound end a recording and the playing of it too */
static gboolean follow_test(GtkWidget *row, GdkFrameClock *clock, gpointer data) {
	TestRow *test = data;
	SoundTestStage stage = get_sound_test_stage();
	gint64 length = get_sound_test_time() / 1000;

	if (stage == test->stage && length == test->length)
		return G_SOURCE_CONTINUE;
	if (stage != SOUND_TEST_PLAYING)
		set_speakers(test, FALSE);
	test->stage = stage;
	test->length = length;
	show_test(test);
	return G_SOURCE_CONTINUE;
}


static void click_record(GtkButton *button, TestRow *test) {
	if (test->stage == SOUND_TEST_RECORDING)
		stop_sound_test();
	else
		record_sound_test();
}


static void click_play(GtkButton *button, TestRow *test) {
	if (test->stage == SOUND_TEST_PLAYING) {
		stop_sound_test();
		return;
	}
	test->stage = SOUND_TEST_PLAYING;
	play_sound_test();
	set_speakers(test, TRUE);
	show_test(test);
}


static void drop_test(GtkWidget *row, TestRow *test) {
	set_speakers(test, FALSE);
	test->stage = SOUND_TEST_EMPTY;
	forget_sound_test();
	show_test(test);
}


static GtkWidget *create_test_row(Session *session) {
	TestRow *test = g_new0(TestRow, 1);

	test->session = session;
	test->row = adw_action_row_new();
	test->record_button = create_icon_button("media-record-symbolic", TEXT_RECORD_TEST, G_CALLBACK(click_record), test);
	test->play_button = create_icon_button("media-playback-start-symbolic", TEXT_PLAY, G_CALLBACK(click_play), test);
	gtk_widget_remove_css_class(test->record_button, "flat");
	gtk_widget_remove_css_class(test->play_button, "flat");
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(test->row), TEXT_SOUND_TEST);
	adw_action_row_add_suffix(ADW_ACTION_ROW(test->row), test->record_button);
	adw_action_row_add_suffix(ADW_ACTION_ROW(test->row), test->play_button);
	g_signal_connect(test->row, "unmap", G_CALLBACK(drop_test), test);
	keep_microphone_open(test->row, session);
	gtk_widget_add_tick_callback(test->row, follow_test, test, g_free);
	show_test(test);
	return test->row;
}


GtkWidget *create_sound_group(Session *session) {
	GtkWidget *group = adw_preferences_group_new();
	GtkWidget *rows[] = {
		create_device_row(TEXT_MICROPHONE, MEDIA_MICROPHONE),
		create_device_row(TEXT_SPEAKERS, MEDIA_SPEAKERS),
		create_test_row(session),
	};

	for (guint index = 0; index < G_N_ELEMENTS(rows); index++)
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), rows[index]);
	return group;
}


static GtkWidget *create_limit_row(Session *session) {
	GtkWidget *scale;
	GtkWidget *row = create_slider_row(TEXT_YOUR_VOICE, LEAST_TALK_LIMIT, MOST_TALK_LIMIT, &get_preferences()->talk_limit,
		NULL, &scale);
	Meter *meter = g_new0(Meter, 1);

	meter->session = session;
	meter->shown = LEAST_TALK_LIMIT;
	gtk_scale_set_has_origin(GTK_SCALE(scale), FALSE);
	gtk_range_set_restrict_to_fill_level(GTK_RANGE(scale), FALSE);
	gtk_range_set_show_fill_level(GTK_RANGE(scale), TRUE);
	gtk_widget_add_css_class(scale, "loudness");
	gtk_widget_add_tick_callback(scale, show_loudness, meter, g_free);
	keep_microphone_open(scale, session);
	g_signal_connect_swapped(scale, "value-changed", G_CALLBACK(apply_voice_choices), session);
	return row;
}


/* The desktop tells about the key whenever it likes, and the name lights up while the user holds it */
static gboolean show_key(GtkWidget *row, GdkFrameClock *clock, gpointer data) {
	const char *use = get_preferences()->talk_way == TALK_WHEN_SWITCHED ? TEXT_SWITCH_KEY_DETAIL : TEXT_TALK_KEY_DETAIL;
	KeyRow *shown = data;
	const char *name = get_talk_key(), *hurdle = find_key_hurdle();

	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), hurdle ? hurdle : use);
	gtk_label_set_text(GTK_LABEL(shown->name), name ? name : "");
	gtk_button_set_label(GTK_BUTTON(shown->button), name ? TEXT_CHANGE : TEXT_CHOOSE_KEY);
	gtk_widget_set_visible(shown->button, !hurdle);
	gtk_widget_set_sensitive(shown->button, can_choose_talk_key());
	set_css_class(shown->name, "success", is_talk_key_down());
	return G_SOURCE_CONTINUE;
}


static void click_choose_key(GtkWidget *button, gpointer data) {
	choose_talk_key(button);
}


static void hold_key(GtkWidget *row, Session *session) {
	hold_talk_key(session);
}


static void release_key(GtkWidget *row, Session *session) {
	release_talk_key(session);
}


static GtkWidget *create_key_row(Session *session) {
	KeyRow *shown = g_new0(KeyRow, 1);
	GtkWidget *row = adw_action_row_new();

	shown->name = gtk_label_new(NULL);
	shown->button = create_suffix_button(TEXT_CHOOSE_KEY, G_CALLBACK(click_choose_key), NULL);
	gtk_widget_add_css_class(shown->name, "heading");
	gtk_widget_set_margin_end(shown->name, SPACING_SMALL);
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), TEXT_TALK_KEY);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), shown->name);
	adw_action_row_add_suffix(ADW_ACTION_ROW(row), shown->button);
	g_signal_connect(row, "map", G_CALLBACK(hold_key), session);
	g_signal_connect(row, "unmap", G_CALLBACK(release_key), session);
	gtk_widget_add_tick_callback(row, show_key, shown, g_free);
	return row;
}


static void show_way_to_talk(const TalkRows *rows) {
	TalkWay way = get_preferences()->talk_way;

	gtk_widget_set_visible(rows->limit, way == TALK_WITH_VOICE);
	gtk_widget_set_visible(rows->key, way != TALK_WITH_VOICE);
	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(rows->group),
		way == TALK_WITH_VOICE ? TEXT_TALK_LIMIT_DETAIL : NULL);
}


static void follow_way_to_talk(AdwComboRow *row, GParamSpec *spec, TalkRows *rows) {
	get_preferences()->talk_way = (TalkWay)adw_combo_row_get_selected(row);
	save_preferences();
	/* As when one joins, nobody hears the user before they press the key */
	if (get_preferences()->talk_way == TALK_WHEN_SWITCHED && rows->session->call.state != CALL_NONE)
		mute_call(rows->session, TRUE);
	apply_voice_choices(rows->session);
	show_way_to_talk(rows);
	report_call(rows->session);
}


GtkWidget *create_talk_group(Session *session) {
	const char *const WAYS[] = {
		[TALK_WITH_VOICE] = TEXT_TALK_WITH_VOICE,
		[TALK_WHILE_HELD] = TEXT_TALK_WHILE_HELD,
		[TALK_WHEN_SWITCHED] = TEXT_TALK_WHEN_SWITCHED,
		[TALK_UNLESS_HELD] = TEXT_TALK_UNLESS_HELD,
		NULL,
	};
	GtkWidget *way = create_long_combo_row(TEXT_TALK_WAY, WAYS, get_preferences()->talk_way);
	TalkRows *rows = g_new0(TalkRows, 1);

	*rows = (TalkRows){session, adw_preferences_group_new(), create_limit_row(session), create_key_row(session)};
	g_signal_connect(way, "notify::selected", G_CALLBACK(follow_way_to_talk), rows);
	g_object_set_data_full(G_OBJECT(rows->group), "rows", rows, g_free);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows->group), way);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows->group), rows->limit);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(rows->group), rows->key);
	show_way_to_talk(rows);
	return rows->group;
}


static void add_switch(GtkWidget *group, const char *title, const char *detail, gboolean *choice, Session *session) {
	GtkWidget *row = create_kept_switch_row(title, detail, choice, NULL);

	g_signal_connect_swapped(row, "notify::active", G_CALLBACK(apply_voice_choices), session);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}


GtkWidget *create_cleaning_group(Session *session) {
	GtkWidget *group = adw_preferences_group_new();

	adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), TEXT_CLEAN_SOUND);
	add_switch(group, TEXT_REMOVE_NOISE, TEXT_REMOVE_NOISE_DETAIL, &get_preferences()->removes_noise, session);
	add_switch(group, TEXT_EVEN_VOICE, TEXT_EVEN_VOICE_DETAIL, &get_preferences()->evens_voice, session);
	return group;
}


void add_voice_groups(AdwPreferencesPage *page, Session *session) {
	GtkWidget *groups[] = {create_sound_group(session), create_cleaning_group(session), create_talk_group(session),
		create_camera_group(session)};

	for (guint index = 0; index < G_N_ELEMENTS(groups); index++)
		adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(groups[index]));
}
