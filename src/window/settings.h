#pragma once

#include <gtk/gtk.h>

#include "session/session.h"
#include "window/recovery.h"

/* The settings dialog: the look and the tray, what notifies and how it sounds, and once signed in what others see and
 * the account */
typedef struct Settings Settings;

Settings *create_settings(Session *session, RecoveryPrompt *recovery);
void present_settings(Settings *settings, GtkWidget *parent);
/* Shows what the session now holds */
void update_settings(Settings *settings);
/* Shows what now notifies, after it changed here or on another device */
void update_notification_settings(Settings *settings);
