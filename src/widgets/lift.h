#pragma once

#include <gtk/gtk.h>

/* Shows its child a way above its own place, without a change of size that would lay out anything else */
#define CRIMSON_TYPE_LIFT (crimson_lift_get_type())
G_DECLARE_FINAL_TYPE(CrimsonLift, crimson_lift, CRIMSON, LIFT, GtkWidget)

GtkWidget *crimson_lift_new(GtkWidget *child);
void crimson_lift_raise(CrimsonLift *lift, double height);
