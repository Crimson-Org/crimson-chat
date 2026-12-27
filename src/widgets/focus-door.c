#include "widgets/focus-door.h"

struct _CrimsonFocusDoor {
	AdwBin parent_instance;
	gboolean (*enter)(gpointer data);
	gpointer data;
};

G_DEFINE_FINAL_TYPE(CrimsonFocusDoor, crimson_focus_door, ADW_TYPE_BIN)


static gboolean crimson_focus_door_focus(GtkWidget *widget, GtkDirectionType direction) {
	CrimsonFocusDoor *door = CRIMSON_FOCUS_DOOR(widget);

	if (gtk_widget_get_focus_child(widget))
		return GTK_WIDGET_CLASS(crimson_focus_door_parent_class)->focus(widget, direction);
	return door->enter(door->data);
}


static void crimson_focus_door_class_init(CrimsonFocusDoorClass *class) {
	GTK_WIDGET_CLASS(class)->focus = crimson_focus_door_focus;
}


static void crimson_focus_door_init(CrimsonFocusDoor *door) {
}


GtkWidget *crimson_focus_door_new(GtkWidget *child, gboolean (*enter)(gpointer data), gpointer data) {
	CrimsonFocusDoor *door = g_object_new(CRIMSON_TYPE_FOCUS_DOOR, "child", child, NULL);

	door->enter = enter;
	door->data = data;
	return GTK_WIDGET(door);
}
