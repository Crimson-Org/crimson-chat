#include "app/preferences.h"
#include "app/sounds.h"
#include "common/app/desktop-notices.h"
#include "common/app/desktop-quiet.h"
#include "lang/en.h"
#include "voice/ring.h"

#define NOTICE "call"

struct Ring {
	Session *session;
	/* The ID of the call that it rings for, or NULL */
	char *shown;
};


Ring *create_ring(Session *session) {
	Ring *ring = g_new0(Ring, 1);

	ring->session = session;
	return ring;
}


static void show_notification(CrimsonRoom *caller, gboolean is_quiet) {
	send_desktop_notice(&(DesktopNotice){
		.id = NOTICE,
		.title = caller->name,
		.body = TEXT_CALLS_YOU,
		.target = caller->id,
		.open_action = "app.open-chat",
		.buttons = {{TEXT_ANSWER, "app.answer-call"}, {TEXT_DECLINE, "app.decline-call"}},
		.stays = !is_quiet,
	});
}


void show_ring(Ring *ring) {
	const Preferences *preferences = get_preferences();
	const Call *call = &ring->session->call;
	gboolean is_quiet = is_desktop_quiet();

	if (g_strcmp0(ring->shown, call->ring) == 0)
		return;
	stop_ringing();
	withdraw_desktop_notice(NOTICE);
	g_set_str(&ring->shown, call->ring);
	if (!call->ring)
		return;
	if (preferences->plays_sounds && !is_quiet)
		start_ringing(preferences->call_sound);
	if (preferences->shows_notifications)
		show_notification(call->caller, is_quiet);
}


void tell_missed_call(CrimsonRoom *caller) {
	g_autofree char *id = g_strdup_printf("missed:%s", caller->id);

	if (!get_preferences()->shows_notifications)
		return;
	send_desktop_notice(&(DesktopNotice){
		.id = id,
		.group = caller->id,
		.title = caller->name,
		.body = TEXT_MISSED_CALL,
		.target = caller->id,
		.open_action = "app.open-chat",
	});
}
