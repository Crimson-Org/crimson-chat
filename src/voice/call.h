#pragma once

#include "rooms/room.h"

typedef struct Session Session;

/* The most that one person can be boosted, and how loud they are until the user changes it, in percent */
#define MOST_PERSON_VOLUME 400
#define USUAL_PERSON_VOLUME 100

typedef enum {
	CALL_NONE,
	CALL_JOINING,
	/* The other one of a direct chat has not answered yet */
	CALL_CALLING,
	CALL_CONNECTED,
	CALL_RECONNECTING,
} CallState;

/* How well the sound of a person arrives */
typedef enum {
	/* Not in the voice chat */
	REACH_ABSENT,
	/* Nor have they answered yet */
	REACH_CALLED,
	REACH_CONNECTING,
	REACH_HEARD,
	REACH_LOST,
} Reach;

/* How good the connection of a person is, from the worst to the best */
typedef enum {
	QUALITY_LOST,
	QUALITY_POOR,
	QUALITY_GOOD,
	QUALITY_EXCELLENT,
} Quality;

typedef struct {
	CrimsonRoom *person;
	Reach reach;
	Quality quality;
	gboolean is_muted, is_own, is_talking;
	/* What their camera and their screen are called while they show them, or NULL */
	char *camera, *screen;
} Talker;

void free_talker(gpointer talker);

/* The one voice chat that the user is in */
typedef struct {
	CallState state;
	/* Its room, which stays after it failed, or NULL */
	CrimsonRoom *room;
	/* Why the last one failed, or NULL */
	char *problem;
	/* Everyone in it, of Talker */
	GPtrArray *talkers;
	/* When it was first connected, by g_get_monotonic_time, or 0 */
	gint64 connected_at;
	/* What the engine measured in the last second, as its event "call-details", or NULL */
	GVariant *details;
	gboolean is_muted;
	/* The others see the user, or will once the camera has started */
	gboolean is_on_camera;
	/* The user's server has voice chat */
	gboolean is_offered;
	/* Counts the voice chats joined, so the events of one left before are told apart from those of the newest */
	gint64 count;
	/* The direct chat that calls the user and the ID of that call, or NULL for both */
	CrimsonRoom *caller;
	char *ring;
} Call;

/* Leaves the voice chat that the user is in */
void join_call(Session *session, CrimsonRoom *room);
void leave_call(Session *session);
void mute_call(Session *session, gboolean is_muted);
void set_on_camera(Session *session, gboolean is_on_camera);
/* The chat that calls the user, which stops to ring for them to join it, or NULL when the call is over. The caller frees
 * it */
CrimsonRoom *take_ring(Session *session);
void decline_ring(Session *session);
/* Whether the user is in the voice chat of the room, or on the way there */
gboolean is_in_call(Session *session, CrimsonRoom *room);
/* Shows what changed about the voice chat or the key */
void report_call(Session *session);
/* How it goes, such as "5 people in voice chat", or how long the one with a person lasts */
char *describe_call(const Call *call);
Quality find_own_quality(const Call *call);
/* Why someone else is not heard, or not well, or NULL when all is well */
const char *describe_reach(const Talker *talker);
/* In percent, and the same in every voice chat */
int get_person_volume(const char *user);
void set_person_volume(Session *session, const char *user, int volume);

/* What the events of the engine do to the call */
void apply_voice_offer(Session *session, GVariantDict *event);
void apply_call_state(Session *session, GVariantDict *event);
void apply_call_people(Session *session, GVariantDict *event);
void apply_call_details(Session *session, GVariantDict *event);
void apply_show_failure(Session *session, GVariantDict *event);
void apply_call_talking(Session *session, GVariantDict *event);
void apply_call_ring(Session *session, GVariantDict *event);
void apply_call_ring_over(Session *session, GVariantDict *event);
void set_up_call(Call *call);
/* The account signed out, which the engine leaves the voice chat for by itself */
void forget_call(Call *call);
