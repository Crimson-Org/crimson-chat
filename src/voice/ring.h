#pragma once

#include "session/session.h"

typedef struct Ring Ring;

/* The call that rings, as a sound and as a notification with the buttons to answer and decline it */
Ring *create_ring(Session *session);
/* session->call changed */
void show_ring(Ring *ring);
/* Nobody answered it */
void tell_missed_call(CrimsonRoom *caller);
