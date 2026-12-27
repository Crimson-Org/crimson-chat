#pragma once

#include <gtk/gtk.h>

#include "session/session.h"

/* Proves that a new device is the user's own: both devices show the same emoji, and the user compares them */
typedef struct VerificationPrompt VerificationPrompt;

VerificationPrompt *create_verification_prompt(Session *session);
/* Opens, goes on or ends as the engine says in session->verification */
void show_verification_step(VerificationPrompt *prompt, GtkWidget *parent);
/* Takes the dialog away, such as when its account signed out */
void close_verification(VerificationPrompt *prompt);
