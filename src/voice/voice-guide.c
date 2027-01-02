#include "app/preferences.h"
#include "lang/en.h"
#include "voice/media-devices.h"
#include "voice/voice-guide.h"
#include "voice/voice-page.h"
#include "voice/voice-setup.h"
#include "widgets/pill-button.h"

typedef struct {
	AdwNavigationView *view;
	Session *session;
	CrimsonRoom *room;
	void (*finished)(gpointer data);
	gpointer data;
} Guide;


static void free_guide(gpointer data) {
	Guide *guide = data;

	g_object_unref(guide->room);
	g_free(guide);
}


gboolean needs_voice_guide(void) {
	return !is_media_ready(MEDIA_MICROPHONE);
}


static void click_start(GtkButton *button, Guide *guide) {
	guide->finished(guide->data);
}


static AdwNavigationPage *create_guide_page(Guide *guide, const char *title, GtkWidget *const *groups, guint count,
	GtkWidget *button) {
	GtkWidget *content = adw_preferences_page_new();
	AdwNavigationPage *page = create_voice_page(title, NULL, content, button);

	for (guint index = 0; index < count; index++)
		adw_preferences_page_add(ADW_PREFERENCES_PAGE(content), ADW_PREFERENCES_GROUP(groups[index]));
	adw_window_title_set_subtitle(find_voice_title(page), guide->room->name);
	return page;
}


/* Whoever goes on with the device that shows wants that one */
static void click_more(GtkButton *button, Guide *guide) {
	Preferences *preferences = get_preferences();
	const char *purpose = guide->room->talkers ? TEXT_JOIN_VOICE_CHAT : TEXT_START_VOICE_CHAT;
	GtkWidget *start = create_pill_button(purpose, "suggested-action");
	GtkWidget *groups[] = {create_talk_group(guide->session)};

	if (needs_voice_guide()) {
		g_set_str(&preferences->media_devices[MEDIA_MICROPHONE], MEDIA_OF_COMPUTER);
		save_preferences();
	}
	g_signal_connect(start, "clicked", G_CALLBACK(click_start), guide);
	adw_navigation_view_push(guide->view, create_guide_page(guide, TEXT_HOW_YOU_TALK, groups, G_N_ELEMENTS(groups), start));
}


void open_voice_guide(AdwNavigationView *view, Session *session, CrimsonRoom *room, void (*finished)(gpointer data),
	gpointer data) {
	/* Plain, since only the button that starts the voice chat stands out */
	GtkWidget *more = create_pill_button(TEXT_MORE_SETTINGS, NULL);
	GtkWidget *groups[] = {create_sound_group(session), create_cleaning_group(session)};
	Guide *guide = g_new(Guide, 1);

	*guide = (Guide){view, session, g_object_ref(room), finished, data};
	g_signal_connect(more, "clicked", G_CALLBACK(click_more), guide);
	AdwNavigationPage *page = create_guide_page(guide, TEXT_YOUR_SOUND, groups, G_N_ELEMENTS(groups), more);
	/* The second page goes before the first */
	g_object_set_data_full(G_OBJECT(page), "guide", guide, free_guide);
	adw_navigation_view_replace(view, &page, 1);
}
