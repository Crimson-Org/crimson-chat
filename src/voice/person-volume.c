#include "lang/en.h"
#include "voice/person-volume.h"
#include "widgets/setting-rows.h"

typedef struct {
	Session *session;
	char *user;
	GtkWidget *slider;
} PersonVolume;


static void free_person_volume(gpointer data) {
	PersonVolume *volume = data;

	g_free(volume->user);
	g_free(volume);
}


static void follow_slider(GtkRange *slider, PersonVolume *volume) {
	set_person_volume(volume->session, volume->user, (int)gtk_range_get_value(slider));
}


GtkWidget *create_person_volume(Session *session, const char *user) {
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	PersonVolume *volume = g_new0(PersonVolume, 1);

	*volume = (PersonVolume){session, g_strdup(user),
		create_slider(TEXT_VOLUME, 0, MOST_PERSON_VOLUME, get_person_volume(user))};
	show_percent(volume->slider);
	gtk_scale_add_mark(GTK_SCALE(volume->slider), USUAL_PERSON_VOLUME, GTK_POS_BOTTOM, NULL);
	gtk_widget_set_hexpand(volume->slider, TRUE);
	g_signal_connect(volume->slider, "value-changed", G_CALLBACK(follow_slider), volume);
	gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name("audio-volume-high-symbolic"));
	gtk_box_append(GTK_BOX(box), volume->slider);
	g_object_set_data_full(G_OBJECT(box), "volume", volume, free_person_volume);
	return box;
}


void show_person_volume(GtkWidget *box) {
	PersonVolume *volume = g_object_get_data(G_OBJECT(box), "volume");
	int percent = get_person_volume(volume->user);

	if ((int)gtk_range_get_value(GTK_RANGE(volume->slider)) != percent)
		gtk_range_set_value(GTK_RANGE(volume->slider), percent);
}
