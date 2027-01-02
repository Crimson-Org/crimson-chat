#include <math.h>

#include <adwaita.h>

#include "media/avatars.h"
#include "session/engine.h"
#include "voice/talking-avatar.h"
#include "widgets/css-class.h"

struct _CrimsonTalkingAvatar {
	GtkWidget parent_instance;
	Session *session;
	/* NULL for the user's own */
	char *user;
	GtkWidget *picture;
	gboolean is_talking, is_called;
	/* How far the ring has grown, from 0 to 1, and when that was */
	double strength;
	gint64 time;
	guint growing;
};

G_DEFINE_FINAL_TYPE(CrimsonTalkingAvatar, crimson_talking_avatar, GTK_TYPE_WIDGET)


static double find_strength(CrimsonTalkingAvatar *avatar, gint64 now) {
	/* Between a quiet and a loud voice, in decibels */
	const double QUIET = -45, LOUD = -12, CALL_SECONDS = 2;

	if (avatar->is_called)
		return (1 - cos((double)now / G_USEC_PER_SEC / CALL_SECONDS * 2 * G_PI)) / 2;
	if (!avatar->is_talking)
		return 0;
	return CLAMP((voice_get_loudness(avatar->session->engine, avatar->user) - QUIET) / (LOUD - QUIET), 0, 1);
}


/* A voice jumps up and down faster than anyone can see, so the ring follows it smoothly, and falls slower than it grows */
static gboolean grow_ring(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
	const double RISE_SECONDS = 0.05, FALL_SECONDS = 0.2, GONE = 0.01;
	CrimsonTalkingAvatar *avatar = CRIMSON_TALKING_AVATAR(widget);
	gint64 now = gdk_frame_clock_get_frame_time(clock);
	double wanted = find_strength(avatar, now), seconds = (double)(now - avatar->time) / G_USEC_PER_SEC;

	avatar->strength += (wanted - avatar->strength)
		* (1 - exp(-seconds / (wanted > avatar->strength ? RISE_SECONDS : FALL_SECONDS)));
	avatar->time = now;
	gtk_widget_queue_draw(widget);
	if (avatar->is_talking || avatar->is_called || avatar->strength > GONE)
		return G_SOURCE_CONTINUE;
	avatar->strength = 0;
	avatar->growing = 0;
	return G_SOURCE_REMOVE;
}


/* One out of sight would keep the whole window drawing */
static void start_growing(CrimsonTalkingAvatar *avatar) {
	GtkWidget *widget = GTK_WIDGET(avatar);

	if (avatar->growing || !(avatar->is_talking || avatar->is_called))
		return;
	if (!gtk_widget_get_mapped(widget) || !adw_get_enable_animations(widget))
		return;
	avatar->time = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(widget));
	avatar->growing = gtk_widget_add_tick_callback(widget, grow_ring, NULL, NULL);
}


static void crimson_talking_avatar_map(GtkWidget *widget) {
	GTK_WIDGET_CLASS(crimson_talking_avatar_parent_class)->map(widget);
	start_growing(CRIMSON_TALKING_AVATAR(widget));
}


static void crimson_talking_avatar_unmap(GtkWidget *widget) {
	CrimsonTalkingAvatar *avatar = CRIMSON_TALKING_AVATAR(widget);

	if (avatar->growing)
		gtk_widget_remove_tick_callback(widget, avatar->growing);
	avatar->growing = 0;
	avatar->strength = 0;
	GTK_WIDGET_CLASS(crimson_talking_avatar_parent_class)->unmap(widget);
}


static void crimson_talking_avatar_snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
	/* The ring that everyone who talks has is this wide, and the rest grows out of it */
	const double RING_WIDTH = 4, FAINT = 0.4;
	const CrimsonTalkingAvatar *avatar = CRIMSON_TALKING_AVATAR(widget);
	float size = (float)gtk_widget_get_width(widget);
	float growth = (float)(RING_WIDTH + avatar->strength * (size / CRIMSON_TALKING_AVATAR_GROWTH - RING_WIDTH));
	graphene_rect_t area = GRAPHENE_RECT_INIT(-growth, -growth, size + 2 * growth, size + 2 * growth);
	GskRoundedRect circle;
	GdkRGBA color;

	if (avatar->strength > 0) {
		gtk_widget_get_color(widget, &color);
		color.alpha *= (float)FAINT;
		gsk_rounded_rect_init_from_rect(&circle, &area, area.size.width / 2);
		gtk_snapshot_push_rounded_clip(snapshot, &circle);
		gtk_snapshot_append_color(snapshot, &color, &area);
		gtk_snapshot_pop(snapshot);
	}
	gtk_widget_snapshot_child(widget, avatar->picture, snapshot);
}


static void crimson_talking_avatar_dispose(GObject *object) {
	g_clear_pointer(&CRIMSON_TALKING_AVATAR(object)->picture, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_talking_avatar_parent_class)->dispose(object);
}


static void crimson_talking_avatar_finalize(GObject *object) {
	g_free(CRIMSON_TALKING_AVATAR(object)->user);
	G_OBJECT_CLASS(crimson_talking_avatar_parent_class)->finalize(object);
}


static void crimson_talking_avatar_class_init(CrimsonTalkingAvatarClass *class) {
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(class);

	widget_class->map = crimson_talking_avatar_map;
	widget_class->unmap = crimson_talking_avatar_unmap;
	widget_class->snapshot = crimson_talking_avatar_snapshot;
	G_OBJECT_CLASS(class)->dispose = crimson_talking_avatar_dispose;
	G_OBJECT_CLASS(class)->finalize = crimson_talking_avatar_finalize;
	gtk_widget_class_set_css_name(widget_class, "talking-avatar");
	gtk_widget_class_set_layout_manager_type(widget_class, GTK_TYPE_BIN_LAYOUT);
}


static void crimson_talking_avatar_init(CrimsonTalkingAvatar *avatar) {
	gtk_widget_set_halign(GTK_WIDGET(avatar), GTK_ALIGN_CENTER);
	gtk_widget_set_valign(GTK_WIDGET(avatar), GTK_ALIGN_CENTER);
}


GtkWidget *crimson_talking_avatar_new(Session *session, const char *user, int size) {
	CrimsonTalkingAvatar *avatar = g_object_new(CRIMSON_TYPE_TALKING_AVATAR, NULL);

	avatar->session = session;
	avatar->user = g_strdup(user);
	avatar->picture = adw_avatar_new(size, NULL, TRUE);
	gtk_widget_set_parent(avatar->picture, GTK_WIDGET(avatar));
	return GTK_WIDGET(avatar);
}


void crimson_talking_avatar_show(CrimsonTalkingAvatar *avatar, const Talker *talker) {
	show_room_avatar(ADW_AVATAR(avatar->picture), talker->person);
	avatar->is_talking = talker->is_talking && !talker->is_muted;
	avatar->is_called = talker->reach == REACH_CALLED;
	set_css_class(GTK_WIDGET(avatar), "talking", avatar->is_talking);
	start_growing(avatar);
}
