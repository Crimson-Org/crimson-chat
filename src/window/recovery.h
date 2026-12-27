#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* A short guide to unlock the older messages with the recovery key, or to get a new key when it is lost, opened from a
 * locked message or the main menu */
typedef struct RecoveryPrompt RecoveryPrompt;

RecoveryPrompt *create_recovery_prompt(Session *session);
void open_unlock_guide(RecoveryPrompt *prompt, GtkWidget *parent);
/* Closes the guide once nothing is locked any more */
void follow_recovery_need(RecoveryPrompt *prompt);
/* A page of the server opened, where a user who gets a new key approves it */
void follow_opened_page(RecoveryPrompt *prompt);
void close_unlock_guide(RecoveryPrompt *prompt);
/* Closes the guide once the key worked, for a NULL reason, or shows the reason it did not. Returns whether the guide
 * shows the reason */
gboolean show_recovery_answer(RecoveryPrompt *prompt, const char *reason);
