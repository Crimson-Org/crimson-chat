#include <dlfcn.h>
#include <unistd.h>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include "voice/computer-sound.h"

/* The voice library in the engine has functions with the same names that do nothing, and the linker would take those */
#define PIPEWIRE_FUNCTIONS(USE) USE(context_connect) USE(context_destroy) USE(context_new) USE(core_disconnect) \
	USE(deinit) USE(init) USE(properties_new) USE(proxy_add_listener) USE(proxy_add_object_listener) \
	USE(proxy_destroy) USE(proxy_get_user_data) USE(stream_add_listener) USE(stream_connect) \
	USE(stream_dequeue_buffer) USE(stream_destroy) USE(stream_get_node_id) USE(stream_new) USE(stream_queue_buffer) \
	USE(thread_loop_destroy) USE(thread_loop_get_loop) USE(thread_loop_new) USE(thread_loop_start) \
	USE(thread_loop_stop)
#define DECLARE(name) __typeof__(pw_##name) *name;
#define LOAD(name) && (*(void **)&pipewire.name = dlsym(library, "pw_" #name))

enum {LEFT, RIGHT, SIDES};

static struct {
	PIPEWIRE_FUNCTIONS(DECLARE)
} pipewire;

/* Something that plays, or the app that it belongs to */
typedef struct {
	ComputerSound *sound;
	struct pw_proxy *proxy;
	struct spa_hook listener;
	/* What it belongs to, or PW_ID_ANY */
	guint32 owner;
	gboolean is_known, is_left_out;
} Player;

/* One channel of something that plays */
typedef struct {
	guint32 owner;
	gboolean is_on[SIDES];
	gboolean is_linked;
} Outlet;

struct ComputerSound {
	Engine *engine;
	/* All below belongs to its thread while that runs */
	struct pw_thread_loop *thread;
	struct pw_context *context;
	struct pw_core *core;
	struct pw_registry *registry;
	struct spa_hook registry_listener;
	struct pw_stream *stream;
	struct spa_hook stream_listener;
	/* By the numbers that PipeWire gives them */
	GHashTable *players, *outlets;
	/* Where the stream takes each side in, or PW_ID_ANY until that is known */
	guint32 inlets[SIDES];
	gint16 block[VOICE_BLOCK * SIDES];
	guint filled;
};


/* The link is gone once what played is */
static void follow_link_end(void *link) {
	pipewire.proxy_destroy(link);
}


static void forget_link(void *link) {
	spa_hook_remove(pipewire.proxy_get_user_data(link));
}


static void link_outlet(ComputerSound *sound, guint32 outlet, guint32 inlet) {
	static const struct pw_proxy_events EVENTS = {
		PW_VERSION_PROXY_EVENTS,
		.destroy = forget_link,
		.removed = follow_link_end,
	};
	g_autofree char *from = g_strdup_printf("%u", outlet), *to = g_strdup_printf("%u", inlet);
	const struct spa_dict_item ends[] = {{PW_KEY_LINK_OUTPUT_PORT, from}, {PW_KEY_LINK_INPUT_PORT, to}};
	struct pw_proxy *link = pw_core_create_object(sound->core, "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK,
		&SPA_DICT_INIT_ARRAY(ends), sizeof(struct spa_hook));

	if (link)
		pipewire.proxy_add_listener(link, pipewire.proxy_get_user_data(link), &EVENTS, link);
}


static gboolean is_shared(const ComputerSound *sound, guint32 id) {
	while (id != PW_ID_ANY) {
		const Player *player = g_hash_table_lookup(sound->players, GUINT_TO_POINTER(id));
		if (!player || !player->is_known || player->is_left_out)
			return FALSE;
		id = player->owner;
	}
	return TRUE;
}


/* Players, their outlets and the inlets become known in any order */
static void link_all(ComputerSound *sound) {
	GHashTableIter iter;
	gpointer id, value;

	if (sound->inlets[LEFT] == PW_ID_ANY || sound->inlets[RIGHT] == PW_ID_ANY)
		return;
	g_hash_table_iter_init(&iter, sound->outlets);
	while (g_hash_table_iter_next(&iter, &id, &value)) {
		Outlet *outlet = value;
		if (outlet->is_linked || !is_shared(sound, outlet->owner))
			continue;
		outlet->is_linked = TRUE;
		for (guint side = 0; side < SIDES; side++) {
			if (outlet->is_on[side])
				link_outlet(sound, GPOINTER_TO_UINT(id), sound->inlets[side]);
		}
	}
}


static guint32 read_id(const struct spa_dict *about, const char *key) {
	const char *id = about ? spa_dict_lookup(about, key) : NULL;

	return id ? (guint32)g_ascii_strtoull(id, NULL, 10) : PW_ID_ANY;
}


/* Whatever has a link group only passes on what others play, such as an equalizer, which may hold the voices too */
static void follow_stream(void *data, const struct pw_node_info *info) {
	Player *player = data;

	if (!(info->change_mask & PW_NODE_CHANGE_MASK_PROPS))
		return;
	player->owner = read_id(info->props, PW_KEY_CLIENT_ID);
	player->is_left_out = info->props && spa_dict_lookup(info->props, PW_KEY_NODE_LINK_GROUP);
	player->is_known = TRUE;
	link_all(player->sound);
}


static void follow_app(void *data, const struct pw_client_info *info) {
	Player *player = data;

	if (!(info->change_mask & PW_CLIENT_CHANGE_MASK_PROPS))
		return;
	player->is_left_out = read_id(info->props, PW_KEY_APP_PROCESS_ID) == (guint32)getpid();
	player->is_known = TRUE;
	link_all(player->sound);
}


static void free_player(gpointer data) {
	Player *player = data;

	spa_hook_remove(&player->listener);
	pipewire.proxy_destroy(player->proxy);
	g_free(player);
}


static void add_player(ComputerSound *sound, guint32 id, const char *type, guint32 version, const void *events) {
	struct pw_proxy *proxy = pw_registry_bind(sound->registry, id, type, version, 0);

	if (!proxy)
		return;
	Player *player = g_new0(Player, 1);
	player->sound = sound;
	player->proxy = proxy;
	player->owner = PW_ID_ANY;
	pipewire.proxy_add_object_listener(proxy, &player->listener, events, player);
	g_hash_table_insert(sound->players, GUINT_TO_POINTER(id), player);
}


/* A channel is named by where its speaker stands, such as FL, SR or FC, and one in the middle is on both sides */
static void add_port(ComputerSound *sound, guint32 id, const struct spa_dict *about) {
	const char *channel = spa_dict_lookup(about, PW_KEY_AUDIO_CHANNEL);
	const char *direction = spa_dict_lookup(about, PW_KEY_PORT_DIRECTION);
	guint32 owner = read_id(about, PW_KEY_NODE_ID);

	if (!channel || !direction)
		return;
	gboolean is_left = g_str_has_suffix(channel, "L"), is_right = g_str_has_suffix(channel, "R");
	if (g_str_equal(direction, "out")) {
		Outlet *outlet = g_new0(Outlet, 1);
		*outlet = (Outlet){.owner = owner, .is_on = {[LEFT] = !is_right, [RIGHT] = !is_left}};
		g_hash_table_insert(sound->outlets, GUINT_TO_POINTER(id), outlet);
	} else if (owner == pipewire.stream_get_node_id(sound->stream)) {
		sound->inlets[is_left ? LEFT : RIGHT] = id;
	}
	link_all(sound);
}


static void follow_new(void *data, uint32_t id, uint32_t permissions, const char *type, uint32_t version,
		const struct spa_dict *about) {
	static const struct pw_client_events APP_EVENTS = {PW_VERSION_CLIENT_EVENTS, .info = follow_app};
	static const struct pw_node_events STREAM_EVENTS = {PW_VERSION_NODE_EVENTS, .info = follow_stream};
	const char *class = about ? spa_dict_lookup(about, PW_KEY_MEDIA_CLASS) : NULL;

	if (g_str_equal(type, PW_TYPE_INTERFACE_Client))
		add_player(data, id, type, PW_VERSION_CLIENT, &APP_EVENTS);
	else if (g_str_equal(type, PW_TYPE_INTERFACE_Node) && g_strcmp0(class, "Stream/Output/Audio") == 0)
		add_player(data, id, type, PW_VERSION_NODE, &STREAM_EVENTS);
	else if (g_str_equal(type, PW_TYPE_INTERFACE_Port) && about)
		add_port(data, id, about);
}


static void follow_gone(void *data, uint32_t id) {
	ComputerSound *sound = data;

	g_hash_table_remove(sound->players, GUINT_TO_POINTER(id));
	g_hash_table_remove(sound->outlets, GUINT_TO_POINTER(id));
}


static void take_samples(ComputerSound *sound, const gint16 *samples, guint count) {
	while (count > 0) {
		guint taken = MIN(count, G_N_ELEMENTS(sound->block) - sound->filled);
		memcpy(sound->block + sound->filled, samples, taken * sizeof *samples);
		sound->filled += taken;
		samples += taken;
		count -= taken;
		if (sound->filled == G_N_ELEMENTS(sound->block)) {
			voice_take_computer(sound->engine, sound->block);
			sound->filled = 0;
		}
	}
}


static void take_sound(void *data) {
	ComputerSound *sound = data;
	struct pw_buffer *buffer;

	while ((buffer = pipewire.stream_dequeue_buffer(sound->stream))) {
		const struct spa_data *part = &buffer->buffer->datas[0];
		if (part->data)
			take_samples(sound, SPA_PTROFF(part->data, part->chunk->offset, const gint16), part->chunk->size / sizeof(gint16));
		pipewire.stream_queue_buffer(sound->stream, buffer);
	}
}


static gboolean open_stream(ComputerSound *sound) {
	static const struct pw_stream_events EVENTS = {PW_VERSION_STREAM_EVENTS, .process = take_sound};
	/* It gives silence while nothing plays, since a pause in what is sent would sound as a delay to the others */
	struct pw_properties *about = pipewire.properties_new(PW_KEY_NODE_NAME, "io.github.CrimsonOrg.CrimsonChat.Computer",
		PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", PW_KEY_NODE_LATENCY,
		G_STRINGIFY(VOICE_BLOCK) "/" G_STRINGIFY(VOICE_RATE), PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL);
	guint8 space[1024];
	struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(space, sizeof space);
	struct spa_audio_info_raw format = {.format = SPA_AUDIO_FORMAT_S16, .rate = VOICE_RATE, .channels = SIDES,
		.position = {[LEFT] = SPA_AUDIO_CHANNEL_FL, [RIGHT] = SPA_AUDIO_CHANNEL_FR}};
	const struct spa_pod *formats[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format)};

	sound->stream = pipewire.stream_new(sound->core, "Computer sound", about);
	if (!sound->stream)
		return FALSE;
	pipewire.stream_add_listener(sound->stream, &sound->stream_listener, &EVENTS, sound);
	return pipewire.stream_connect(sound->stream, PW_DIRECTION_INPUT, PW_ID_ANY, PW_STREAM_FLAG_MAP_BUFFERS, formats,
		G_N_ELEMENTS(formats)) >= 0;
}


static gboolean start_sound(ComputerSound *sound) {
	static const struct pw_registry_events EVENTS = {
		PW_VERSION_REGISTRY_EVENTS,
		.global = follow_new,
		.global_remove = follow_gone,
	};

	sound->thread = pipewire.thread_loop_new("computer-sound", NULL);
	sound->context = sound->thread ? pipewire.context_new(pipewire.thread_loop_get_loop(sound->thread), NULL, 0) : NULL;
	/* One that goes away takes the pictures along too, which ends the sharing */
	sound->core = sound->context ? pipewire.context_connect(sound->context, NULL, 0) : NULL;
	if (!sound->core || !open_stream(sound))
		return FALSE;
	sound->registry = pw_core_get_registry(sound->core, PW_VERSION_REGISTRY, 0);
	pw_registry_add_listener(sound->registry, &sound->registry_listener, &EVENTS, sound);
	return pipewire.thread_loop_start(sound->thread) >= 0;
}


static gboolean load_pipewire(void) {
	static void *library;

	if (!library)
		library = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
	return library PIPEWIRE_FUNCTIONS(LOAD);
}


ComputerSound *open_computer_sound(Engine *engine) {
	if (!load_pipewire()) {
		g_message("the sound of the computer cannot be shared: %s", dlerror());
		return NULL;
	}
	ComputerSound *sound = g_new0(ComputerSound, 1);
	pipewire.init(NULL, NULL);
	sound->engine = engine;
	sound->players = g_hash_table_new_full(NULL, NULL, NULL, free_player);
	sound->outlets = g_hash_table_new_full(NULL, NULL, NULL, g_free);
	sound->inlets[LEFT] = sound->inlets[RIGHT] = PW_ID_ANY;
	if (!start_sound(sound)) {
		g_message("the sound of the computer cannot be shared: %s", g_strerror(errno));
		g_clear_pointer(&sound, close_computer_sound);
	}
	return sound;
}


void close_computer_sound(ComputerSound *sound) {
	if (sound->thread)
		pipewire.thread_loop_stop(sound->thread);
	g_hash_table_unref(sound->players);
	g_hash_table_unref(sound->outlets);
	if (sound->stream)
		pipewire.stream_destroy(sound->stream);
	if (sound->registry)
		pipewire.proxy_destroy((struct pw_proxy *)sound->registry);
	if (sound->core)
		pipewire.core_disconnect(sound->core);
	if (sound->context)
		pipewire.context_destroy(sound->context);
	if (sound->thread)
		pipewire.thread_loop_destroy(sound->thread);
	pipewire.deinit();
	g_free(sound);
}
