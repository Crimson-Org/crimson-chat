#include "conversation/message.h"
#include "lang/en.h"
#include "rooms/room.h"
#include "session/fields.h"

G_DEFINE_FINAL_TYPE(CrimsonMessage, crimson_message, G_TYPE_OBJECT)


static void finalize_message(GObject *object) {
	CrimsonMessage *message = CRIMSON_MESSAGE(object);
	g_free(message->markup);
	g_free(message->id);
	g_free(message->sender_id);
	g_free(message->sender);
	g_free(message->text);
	g_free(message->summary);
	g_free(message->avatar);
	g_free(message->source);
	g_clear_pointer(&message->blocks, g_variant_unref);
	g_clear_pointer(&message->revealed_blocks, g_variant_unref);
	g_free(message->event_id);
	g_free(message->reply_sender_id);
	g_free(message->transaction);
	g_free(message->reply_id);
	g_free(message->thread_id);
	g_free(message->reply_sender);
	g_free(message->reply_text);
	g_clear_pointer(&message->reactions, g_variant_unref);
	g_clear_pointer(&message->poll, g_variant_unref);
	g_free(message->link);
	g_free(message->place_link);
	g_free(message->old_room);
	g_free(message->media_name);
	g_free(message->media_preview);
	g_free(message->media_file);
	g_clear_pointer(&message->media_waveform, g_array_unref);
	G_OBJECT_CLASS(crimson_message_parent_class)->finalize(object);
}


static void crimson_message_class_init(CrimsonMessageClass *class) {
	G_OBJECT_CLASS(class)->finalize = finalize_message;
}


static void crimson_message_init(CrimsonMessage *message) {
}


static MessageKind read_kind(GVariantDict *fields) {
	static const struct {
		const char *name;
		MessageKind kind;
	} KINDS[] = {
		{"message", MESSAGE_TEXT},
		{"change", MESSAGE_CHANGE},
		{"day", MESSAGE_DAY},
		{"read-marker", MESSAGE_READ_MARKER},
	};
	const char *name = NULL;

	g_variant_dict_lookup(fields, "kind", "&s", &name);
	for (guint index = 0; name && index < G_N_ELEMENTS(KINDS); index++)
		if (g_str_equal(KINDS[index].name, name))
			return KINDS[index].kind;
	return MESSAGE_TEXT;
}


static MediaKind read_media_kind(GVariantDict *fields) {
	static const struct {
		const char *name;
		MediaKind kind;
	} KINDS[] = {
		{"image", MEDIA_IMAGE},
		{"video", MEDIA_VIDEO},
		{"audio", MEDIA_AUDIO},
		{"file", MEDIA_FILE},
	};
	const char *name = NULL;

	g_variant_dict_lookup(fields, "media-kind", "&s", &name);
	for (guint index = 0; name && index < G_N_ELEMENTS(KINDS); index++)
		if (g_str_equal(KINDS[index].name, name))
			return KINDS[index].kind;
	return MEDIA_NONE;
}


static GVariant *read_list(GVariantDict *fields, const char *key) {
	GVariant *list = g_variant_dict_lookup_value(fields, key, G_VARIANT_TYPE("av"));

	return list ? list : g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARIANT, NULL, 0));
}


static GArray *read_waveform(GVariantDict *fields) {
	const double LOUDEST = 1024;
	GArray *waveform = g_array_new(FALSE, FALSE, sizeof(double));
	g_autoptr(GVariant) list = g_variant_dict_lookup_value(fields, "media-waveform", G_VARIANT_TYPE("av"));

	for (gsize index = 0; list && index < g_variant_n_children(list); index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(list, index);
		g_autoptr(GVariant) value = g_variant_get_variant(boxed);
		double loudness = (double)g_variant_get_int64(value) / LOUDEST;
		g_array_append_val(waveform, loudness);
	}
	return waveform;
}


CrimsonMessage *crimson_message_new(GVariant *variant) {
	g_auto(GVariantDict) fields = G_VARIANT_DICT_INIT(variant);
	CrimsonMessage *message = g_object_new(CRIMSON_TYPE_MESSAGE, NULL);

	message->kind = read_kind(&fields);
	g_variant_dict_lookup(&fields, "more-changes", "x", &message->more_changes);
	message->is_in_run = read_flag(&fields, "is-in-run");
	message->id = read_text(&fields, "id");
	message->event_id = read_text(&fields, "event-id");
	message->transaction = read_text(&fields, "transaction");
	message->reply_id = read_text(&fields, "reply-id");
	message->thread_id = read_text(&fields, "thread-id");
	message->reply_sender_id = read_text(&fields, "reply-sender-id");
	message->reply_sender = read_text(&fields, "reply-sender");
	message->reply_text = read_text(&fields, "reply-text");
	message->reactions = read_list(&fields, "reactions");
	message->poll = g_variant_dict_lookup_value(&fields, "poll", G_VARIANT_TYPE_VARDICT);
	message->link = read_text(&fields, "link");
	message->place_link = read_text(&fields, "place-link");
	message->old_room = read_text(&fields, "old-room");
	g_variant_dict_lookup(&fields, "latitude", "d", &message->latitude);
	g_variant_dict_lookup(&fields, "longitude", "d", &message->longitude);
	message->is_place_of_sender = read_flag(&fields, "is-place-of-sender");
	message->is_live_place = read_flag(&fields, "is-live-place");
	g_variant_dict_lookup(&fields, "live-until", "x", &message->live_until);
	g_variant_dict_lookup(&fields, "place-time", "x", &message->place_time);
	g_variant_dict_lookup(&fields, "thread-replies", "x", &message->thread_replies);
	message->sender_id = read_text(&fields, "sender-id");
	message->sender = read_text(&fields, "sender");
	message->text = read_text(&fields, "text");
	message->markup = read_text(&fields, "markup");
	message->summary = read_text(&fields, "summary");
	message->avatar = read_text(&fields, "avatar");
	message->source = read_text(&fields, "source");
	message->blocks = read_list(&fields, "blocks");
	message->revealed_blocks = read_list(&fields, "revealed-blocks");
	message->is_emoji_only = read_flag(&fields, "is-emoji-only");
	message->is_single_emoji = read_flag(&fields, "is-single-emoji");
	message->is_mention = read_flag(&fields, "is-mention");
	message->is_sticker = read_flag(&fields, "is-sticker");
	message->is_gif = read_flag(&fields, "is-gif");
	g_variant_dict_lookup(&fields, "time", "x", &message->time);
	message->is_own = read_flag(&fields, "is-own");
	message->is_editable = read_flag(&fields, "is-editable");
	message->is_sending = read_flag(&fields, "is-sending");
	g_variant_dict_lookup(&fields, "upload-sent", "x", &message->upload_sent);
	g_variant_dict_lookup(&fields, "upload-total", "x", &message->upload_total);
	message->failed = read_flag(&fields, "failed");
	message->is_edited = read_flag(&fields, "is-edited");
	message->is_read = read_flag(&fields, "is-read");
	message->is_encrypted_failure = read_flag(&fields, "is-encrypted-failure");
	message->media_kind = read_media_kind(&fields);
	message->media_name = read_text(&fields, "media-name");
	message->media_preview = read_text(&fields, "media-preview");
	message->media_file = read_text(&fields, "media-file");
	g_variant_dict_lookup(&fields, "media-size", "x", &message->media_size);
	g_variant_dict_lookup(&fields, "media-duration", "x", &message->media_duration);
	message->media_waveform = read_waveform(&fields);
	message->is_voice = read_flag(&fields, "is-voice");
	g_variant_dict_lookup(&fields, "media-width", "x", &message->media_width);
	g_variant_dict_lookup(&fields, "media-height", "x", &message->media_height);
	message->has_pictures = read_flag(&fields, "has-pictures");
	message->is_hidden = read_flag(&fields, "is-hidden");
	message->hides_pictures = read_flag(&fields, "hides-pictures");
	if (message->is_live_place)
		describe_live_place(message);
	return message;
}


gboolean has_hidden_media(CrimsonMessage *message) {
	gboolean is_seen = message->media_kind == MEDIA_IMAGE || message->media_kind == MEDIA_VIDEO;

	return message->is_hidden && is_seen && !message->media_file[0];
}


char *describe_upload(CrimsonMessage *message) {
	/* As wide as a digit */
	const char *FIGURE_SPACE = "\u2007";
	const int UNIT_STEP = 1000;
	g_autofree char *total = g_format_size((guint64)message->upload_total);
	g_autoptr(GString) sent = g_string_new(NULL);
	double unit = 1;

	while ((double)message->upload_total / unit >= UNIT_STEP)
		unit *= UNIT_STEP;
	/* The text stays as wide while its numbers grow, so what stands beside it does not move */
	int width = g_snprintf(NULL, 0, "%.1f", (double)message->upload_total / unit);
	g_string_printf(sent, "%.1f", (double)message->upload_sent / unit);
	while ((int)sent->len < width) {
		g_string_prepend(sent, FIGURE_SPACE);
		width += (int)strlen(FIGURE_SPACE) - 1;
	}
	return g_strdup_printf(TEXT_UPLOADED, sent->str, total);
}


gboolean is_live(CrimsonMessage *message) {
	return message->live_until > g_get_real_time() / 1000;
}


static char *describe_live_time(CrimsonMessage *message) {
	if (!is_live(message))
		return g_strdup(TEXT_LIVE_ENDED);
	g_autoptr(GDateTime) end = g_date_time_new_from_unix_local(message->live_until / 1000);
	g_autofree char *clock = end ? g_date_time_format(end, "%H:%M") : g_strdup("");
	return g_strdup_printf(TEXT_LIVE_UNTIL, clock);
}


static char *describe_place_time(CrimsonMessage *message) {
	if (!message->place_link[0])
		return g_strdup(is_live(message) ? TEXT_LIVE_WAITING : TEXT_LIVE_NO_PLACE);
	g_autofree char *time = describe_time(message->place_time);
	return g_strdup_printf(TEXT_LIVE_UPDATED, time);
}


void describe_live_place(CrimsonMessage *message) {
	g_autofree char *live = describe_live_time(message), *update = describe_place_time(message);
	g_autofree char *title = g_markup_printf_escaped("<b>%s</b>", live);
	g_autofree char *line = g_markup_printf_escaped("<span alpha='75%%'>%s</span>", update);

	g_free(message->text);
	message->text = g_strdup_printf("%s - %s", live, update);
	g_clear_pointer(&message->blocks, g_variant_unref);
	message->blocks = g_variant_ref_sink(g_variant_new_parsed("[<{'markup': <%s>}>, <{'markup': <%s>}>]", title, line));
}


gboolean is_bare(CrimsonMessage *message) {
	return (message->is_single_emoji || message->is_sticker || message->is_gif) && !*message->reply_text && message->thread_replies == 0;
}


gboolean is_bare_emoji(CrimsonMessage *message) {
	return message->is_single_emoji && is_bare(message);
}


char *find_only_emoji(CrimsonMessage *message) {
	g_autofree char *only = NULL;
	gsize count = g_variant_n_children(message->blocks);

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(message->blocks, index);
		g_autoptr(GVariant) block = g_variant_get_variant(boxed);
		g_autoptr(GVariantIter) pictures = NULL;
		GVariant *picture;
		if (!g_variant_lookup(block, "pictures", "av", &pictures))
			continue;
		while (g_variant_iter_loop(pictures, "v", &picture)) {
			const char *request = g_variant_get_string(picture, NULL);
			if (only && !g_str_equal(only, request)) {
				g_variant_unref(picture);
				return NULL;
			}
			g_set_str(&only, request);
		}
	}
	return only && only[0] ? g_steal_pointer(&only) : NULL;
}


gboolean has_line_below_text(CrimsonMessage *message) {
	return message->link[0] || g_variant_n_children(message->reactions) > 0;
}
