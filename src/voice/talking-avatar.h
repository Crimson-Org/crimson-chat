#pragma once

#include "session/session.h"

/* The ring reaches past the widget by up to its size divided by this */
#define CRIMSON_TALKING_AVATAR_GROWTH 6

/* The picture of a person in the voice chat, in a ring that grows with how loud they talk, and slowly
 * comes and goes while they are called */
#define CRIMSON_TYPE_TALKING_AVATAR (crimson_talking_avatar_get_type())
G_DECLARE_FINAL_TYPE(CrimsonTalkingAvatar, crimson_talking_avatar, CRIMSON, TALKING_AVATAR, GtkWidget)

/* The user ID is NULL for the user's own */
GtkWidget *crimson_talking_avatar_new(Session *session, const char *user, int size);
void crimson_talking_avatar_show(CrimsonTalkingAvatar *avatar, const Talker *talker);
