#include "widgets/lift.h"

struct _CrimsonLift {
	GtkWidget parent_instance;
	GtkWidget *child;
	double height;
};

G_DEFINE_FINAL_TYPE(CrimsonLift, crimson_lift, GTK_TYPE_WIDGET)


static void crimson_lift_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
	int *minimum_baseline, int *natural_baseline) {
	gtk_widget_measure(CRIMSON_LIFT(widget)->child, orientation, for_size, minimum, natural, NULL, NULL);
}


static void crimson_lift_size_allocate(GtkWidget *widget, int width, int height, int baseline) {
	CrimsonLift *lift = CRIMSON_LIFT(widget);

	gtk_widget_allocate(lift->child, width, height, -1,
		gsk_transform_translate(NULL, &GRAPHENE_POINT_INIT(0, (float)-lift->height)));
}


static void crimson_lift_dispose(GObject *object) {
	g_clear_pointer(&CRIMSON_LIFT(object)->child, gtk_widget_unparent);
	G_OBJECT_CLASS(crimson_lift_parent_class)->dispose(object);
}


static void crimson_lift_class_init(CrimsonLiftClass *class) {
	GTK_WIDGET_CLASS(class)->measure = crimson_lift_measure;
	GTK_WIDGET_CLASS(class)->size_allocate = crimson_lift_size_allocate;
	G_OBJECT_CLASS(class)->dispose = crimson_lift_dispose;
}


static void crimson_lift_init(CrimsonLift *lift) {
}


GtkWidget *crimson_lift_new(GtkWidget *child) {
	CrimsonLift *lift = g_object_new(CRIMSON_TYPE_LIFT, NULL);

	lift->child = child;
	gtk_widget_set_parent(child, GTK_WIDGET(lift));
	return GTK_WIDGET(lift);
}


/* The child takes its new place at once, since the frame that moved what it follows is about to be drawn */
void crimson_lift_raise(CrimsonLift *lift, double height) {
	GtkWidget *widget = GTK_WIDGET(lift);

	if (lift->height == height)
		return;
	lift->height = height;
	if (gtk_widget_get_width(widget) > 0)
		crimson_lift_size_allocate(widget, gtk_widget_get_width(widget), gtk_widget_get_height(widget), -1);
}
