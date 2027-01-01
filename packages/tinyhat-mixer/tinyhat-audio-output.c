#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/raw.h>
#include <spa/param/param.h>
#include <spa/param/profile.h>
#include <spa/param/props.h>
#include <spa/param/route.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#include <spa/pod/parser.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAXIDS = 64, MAXITEMS = 256, TIMEOUT = 5 };

typedef struct {
	int ids[MAXIDS];
	uint32_t count;
} Ids;

typedef struct {
	int index, priority;
	enum spa_param_availability available;
} Profile;

typedef struct {
	int index;
	enum spa_param_availability available;
	char name[128], desc[256];
	Ids profiles, devices;
} Route;

typedef struct {
	uint32_t id;
	struct pw_proxy *proxy;
	struct spa_hook listener;
	char name[256], desc[256];
	Profile profiles[MAXITEMS];
	Route routes[MAXITEMS];
	int nprofiles, nroutes, profile;
	int active[MAXIDS], nactive;
} Card;

typedef struct {
	uint32_t id;
	struct pw_proxy *proxy;
	struct spa_hook listener;
	char name[256], desc[256];
	int card, device, nchannels;
	float volume;
	bool mute;
} Sink;

static struct pw_main_loop *loop;
static struct pw_core *core;
static struct pw_registry *registry;
static struct pw_metadata *metadata;
static struct spa_hook metadata_listener;
static Card *cards[32];
static Sink *sinks[128];
static int ncards, nsinks, pending;
static bool synced, failed;
static char current[256];

static bool contains(const Ids *ids, int id)
{
	for (uint32_t i = 0; i < ids->count; i++)
		if (ids->ids[i] == id)
			return true;
	return false;
}

static void copy_ids(Ids *ids, const struct spa_pod *pod)
{
	ids->count = pod ? spa_pod_copy_array(pod, SPA_TYPE_Int, ids->ids, MAXIDS) : 0;
}

static void copy_text(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
	for (char *p = dst; *p; p++)
		if (*p == '\t' || *p == '\n')
			*p = ' ';
}

static void card_param(void *data, int, uint32_t id, uint32_t, uint32_t, const struct spa_pod *param)
{
	Card *c = data;
	int index = -1, priority = 0, device = -1;
	uint32_t direction = SPA_DIRECTION_INPUT, available = SPA_PARAM_AVAILABILITY_unknown;
	const char *name = nullptr, *desc = nullptr;
	struct spa_pod *profiles = nullptr, *devices = nullptr;

	if (!param)
		return;
	switch (id) {
	case SPA_PARAM_EnumProfile:
		if (c->nprofiles < MAXITEMS && spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamProfile, nullptr,
				SPA_PARAM_PROFILE_index, SPA_POD_Int(&index), SPA_PARAM_PROFILE_priority, SPA_POD_OPT_Int(&priority),
				SPA_PARAM_PROFILE_available, SPA_POD_OPT_Id(&available)) >= 0)
			c->profiles[c->nprofiles++] = (Profile){ index, priority, available };
		break;
	case SPA_PARAM_Profile:
		if (spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamProfile, nullptr, SPA_PARAM_PROFILE_index, SPA_POD_Int(&index)) >= 0)
			c->profile = index;
		break;
	case SPA_PARAM_EnumRoute:
		if (c->nroutes < MAXITEMS && spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamRoute, nullptr,
				SPA_PARAM_ROUTE_index, SPA_POD_Int(&index), SPA_PARAM_ROUTE_direction, SPA_POD_Id(&direction),
				SPA_PARAM_ROUTE_name, SPA_POD_OPT_String(&name), SPA_PARAM_ROUTE_description, SPA_POD_OPT_String(&desc),
				SPA_PARAM_ROUTE_available, SPA_POD_OPT_Id(&available), SPA_PARAM_ROUTE_profiles, SPA_POD_OPT_Pod(&profiles),
				SPA_PARAM_ROUTE_devices, SPA_POD_OPT_Pod(&devices)) >= 0 && direction == SPA_DIRECTION_OUTPUT) {
			Route *r = &c->routes[c->nroutes++];
			r->index = index;
			r->available = available;
			copy_text(r->name, sizeof r->name, name);
			copy_text(r->desc, sizeof r->desc, desc ? desc : name);
			copy_ids(&r->profiles, profiles);
			copy_ids(&r->devices, devices);
		}
		break;
	case SPA_PARAM_Route:
		if (c->nactive < MAXIDS && spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamRoute, nullptr,
				SPA_PARAM_ROUTE_index, SPA_POD_Int(&index), SPA_PARAM_ROUTE_direction, SPA_POD_Id(&direction),
				SPA_PARAM_ROUTE_device, SPA_POD_OPT_Int(&device)) >= 0 && direction == SPA_DIRECTION_OUTPUT)
			c->active[c->nactive++] = index;
		break;
	}
}

static const struct pw_device_events card_events = { PW_VERSION_DEVICE_EVENTS, .param = card_param };

static void sink_info(void *data, const struct pw_node_info *info)
{
	Sink *s = data;
	const char *v;
	if (!info->props)
		return;
	if ((v = spa_dict_lookup(info->props, PW_KEY_DEVICE_ID)))
		s->card = atoi(v);
	if ((v = spa_dict_lookup(info->props, "card.profile.device")))
		s->device = atoi(v);
	if ((v = spa_dict_lookup(info->props, PW_KEY_NODE_DESCRIPTION)))
		copy_text(s->desc, sizeof s->desc, v);
}

static void sink_param(void *data, int, uint32_t id, uint32_t, uint32_t, const struct spa_pod *param)
{
	Sink *s = data;
	const struct spa_pod_prop *p;
	float volumes[SPA_AUDIO_MAX_CHANNELS];
	if (id != SPA_PARAM_Props || !param || !spa_pod_is_object(param))
		return;
	SPA_POD_OBJECT_FOREACH((const struct spa_pod_object *)param, p)
		if (p->key == SPA_PROP_mute)
			spa_pod_get_bool(&p->value, &s->mute);
		else if (p->key == SPA_PROP_channelVolumes && (s->nchannels = spa_pod_copy_array(&p->value, SPA_TYPE_Float, volumes, SPA_N_ELEMENTS(volumes)))) {
			s->volume = 0;
			for (int i = 0; i < s->nchannels; i++)
				s->volume = SPA_MAX(s->volume, volumes[i]);
		}
}

static const struct pw_node_events sink_events = { PW_VERSION_NODE_EVENTS, .info = sink_info, .param = sink_param };

static int metadata_property(void *, uint32_t subject, const char *key, const char *, const char *value)
{
	struct spa_json it[2];
	char k[64];
	const char *v;
	if (subject != PW_ID_CORE || !key || strcmp(key, "default.audio.sink"))
		return 0;
	*current = '\0';
	if (!value)
		return 0;
	spa_json_init(&it[0], value, strlen(value));
	if (spa_json_enter_object(&it[0], &it[1]) <= 0)
		return 0;
	while (spa_json_get_string(&it[1], k, sizeof k) > 0) {
		if (!strcmp(k, "name")) {
			spa_json_get_string(&it[1], current, sizeof current);
			break;
		}
		if (spa_json_next(&it[1], &v) <= 0)
			break;
	}
	return 0;
}

static const struct pw_metadata_events metadata_events = { PW_VERSION_METADATA_EVENTS, .property = metadata_property };

static void registry_global(void *, uint32_t id, uint32_t, const char *type, uint32_t, const struct spa_dict *props)
{
	const char *cls = props ? spa_dict_lookup(props, PW_KEY_MEDIA_CLASS) : nullptr, *v;
	if (!strcmp(type, PW_TYPE_INTERFACE_Device) && cls && !strcmp(cls, "Audio/Device") && ncards < (int)SPA_N_ELEMENTS(cards)) {
		Card *c = calloc(1, sizeof *c);
		if (!c || !(c->proxy = pw_registry_bind(registry, id, type, PW_VERSION_DEVICE, 0))) {
			free(c);
			return;
		}
		c->id = id;
		c->profile = -1;
		copy_text(c->name, sizeof c->name, spa_dict_lookup(props, PW_KEY_DEVICE_NAME));
		v = spa_dict_lookup(props, PW_KEY_DEVICE_DESCRIPTION);
		copy_text(c->desc, sizeof c->desc, v ? v : c->name);
		cards[ncards++] = c;
		pw_proxy_add_object_listener(c->proxy, &c->listener, &card_events, c);
		for (const uint32_t *p = (const uint32_t[]){ SPA_PARAM_EnumProfile, SPA_PARAM_Profile, SPA_PARAM_EnumRoute, SPA_PARAM_Route, 0 }; *p; p++)
			pw_device_enum_params((struct pw_device *)c->proxy, 0, *p, 0, UINT32_MAX, nullptr);
	} else if (!strcmp(type, PW_TYPE_INTERFACE_Node) && cls && !strcmp(cls, "Audio/Sink") && nsinks < (int)SPA_N_ELEMENTS(sinks)) {
		Sink *s = calloc(1, sizeof *s);
		if (!s || !(s->proxy = pw_registry_bind(registry, id, type, PW_VERSION_NODE, 0))) {
			free(s);
			return;
		}
		s->id = id;
		s->card = s->device = -1;
		s->volume = 1;
		copy_text(s->name, sizeof s->name, spa_dict_lookup(props, PW_KEY_NODE_NAME));
		v = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
		copy_text(s->desc, sizeof s->desc, v ? v : s->name);
		sinks[nsinks++] = s;
		pw_proxy_add_object_listener(s->proxy, &s->listener, &sink_events, s);
		pw_node_enum_params((struct pw_node *)s->proxy, 0, SPA_PARAM_Props, 0, UINT32_MAX, nullptr);
	} else if (!metadata && !strcmp(type, PW_TYPE_INTERFACE_Metadata) && props &&
			(v = spa_dict_lookup(props, PW_KEY_METADATA_NAME)) && !strcmp(v, "default")) {
		if ((metadata = pw_registry_bind(registry, id, type, PW_VERSION_METADATA, 0)))
			pw_metadata_add_listener(metadata, &metadata_listener, &metadata_events, nullptr);
	}
}

static void registry_global_remove(void *, uint32_t id)
{
	for (int i = 0; i < nsinks; i++)
		if (sinks[i]->id == id) {
			spa_hook_remove(&sinks[i]->listener);
			pw_proxy_destroy(sinks[i]->proxy);
			free(sinks[i]);
			sinks[i] = sinks[--nsinks];
			return;
		}
}

static const struct pw_registry_events registry_events = {
	PW_VERSION_REGISTRY_EVENTS, .global = registry_global, .global_remove = registry_global_remove
};

static void core_done(void *, uint32_t id, int seq)
{
	if (id == PW_ID_CORE && seq == pending) {
		synced = true;
		pw_main_loop_quit(loop);
	}
}

static void core_error(void *, uint32_t id, int, int res, const char *message)
{
	if (id != PW_ID_CORE)
		return;
	fprintf(stderr, "tinyhat-audio-output: %s (%s)\n", message, spa_strerror(res));
	failed = true;
	pw_main_loop_quit(loop);
}

static const struct pw_core_events core_events = { PW_VERSION_CORE_EVENTS, .done = core_done, .error = core_error };

static void expired(void *, uint64_t)
{
	pw_main_loop_quit(loop);
}

static bool roundtrip(void)
{
	synced = false;
	pending = pw_core_sync(core, PW_ID_CORE, 0);
	if (!failed)
		pw_main_loop_run(loop);
	return synced && !failed;
}

static void pause_ms(int ms)
{
	struct pw_loop *l = pw_main_loop_get_loop(loop);
	struct timespec t = { ms / 1000, ms % 1000 * 1000000L };
	struct spa_source *timer = pw_loop_add_timer(l, expired, nullptr);
	pending = -1;
	pw_loop_update_timer(l, timer, &t, nullptr, false);
	if (!failed)
		pw_main_loop_run(loop);
	pw_loop_destroy_source(l, timer);
}

static Sink *sink_for(const Card *c, const Route *r)
{
	for (int i = 0; i < nsinks; i++)
		if (sinks[i]->card == (int)c->id && contains(&r->devices, sinks[i]->device))
			return sinks[i];
	return nullptr;
}

static bool sink_has_route(const Sink *s)
{
	for (int i = 0; i < ncards; i++)
		if ((int)cards[i]->id == s->card)
			for (int j = 0; j < cards[i]->nroutes; j++)
				if (contains(&cards[i]->routes[j].devices, s->device))
					return true;
	return false;
}

static bool is_active(const Card *c, const Route *r)
{
	const Sink *s = sink_for(c, r);
	if (!s || strcmp(s->name, current))
		return false;
	for (int i = 0; i < c->nactive; i++)
		if (c->active[i] == r->index)
			return true;
	return false;
}

static void list(void)
{
	for (int i = 0; i < ncards; i++)
		for (int j = 0; j < cards[i]->nroutes; j++) {
			const Card *c = cards[i];
			const Route *r = &c->routes[j];
			bool active = is_active(c, r);
			if (r->available == SPA_PARAM_AVAILABILITY_no && !active)
				continue;
			printf("%d\t%s:%s\t%s\t%s\n", active, c->name, r->name, r->desc, c->desc);
		}
	for (int i = 0; i < nsinks; i++)
		if (!sink_has_route(sinks[i]))
			printf("%d\t%s\t%s\t\n", !strcmp(sinks[i]->name, current), sinks[i]->name, sinks[i]->desc);
}

static bool make_default(const Sink *s)
{
	char json[600], name[520];
	if (!metadata)
		return false;
	spa_json_encode_string(name, sizeof name, s->name);
	snprintf(json, sizeof json, "{ \"name\": %s }", name);
	pw_metadata_set_property(metadata, PW_ID_CORE, "default.configured.audio.sink", "Spa:String:JSON", json);
	return roundtrip();
}

static bool use_route(Card *c, const Route *r)
{
	uint8_t buf[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
	Sink *s;

	if (!contains(&r->profiles, c->profile)) {
		const Profile *best = nullptr;
		for (int i = 0; i < c->nprofiles; i++) {
			const Profile *p = &c->profiles[i];
			if (contains(&r->profiles, p->index) && p->available != SPA_PARAM_AVAILABILITY_no && (!best || p->priority > best->priority))
				best = p;
		}
		if (!best)
			return false;
		pw_device_set_param((struct pw_device *)c->proxy, SPA_PARAM_Profile, 0, spa_pod_builder_add_object(&b,
			SPA_TYPE_OBJECT_ParamProfile, SPA_PARAM_Profile, SPA_PARAM_PROFILE_index, SPA_POD_Int(best->index),
			SPA_PARAM_PROFILE_save, SPA_POD_Bool(true)));
		if (!roundtrip())
			return false;
	}
	for (int i = 0; !(s = sink_for(c, r)) && i < TIMEOUT * 10; i++) {
		pause_ms(100);
		if (!roundtrip())
			return false;
	}
	if (!s)
		return false;
	spa_pod_builder_init(&b, buf, sizeof buf);
	pw_device_set_param((struct pw_device *)c->proxy, SPA_PARAM_Route, 0, spa_pod_builder_add_object(&b,
		SPA_TYPE_OBJECT_ParamRoute, SPA_PARAM_Route, SPA_PARAM_ROUTE_index, SPA_POD_Int(r->index),
		SPA_PARAM_ROUTE_device, SPA_POD_Int(s->device), SPA_PARAM_ROUTE_save, SPA_POD_Bool(true)));
	return roundtrip() && make_default(s);
}

static bool set(const char *want)
{
	for (int i = 0; i < ncards; i++) {
		size_t n = strlen(cards[i]->name);
		if (strncmp(want, cards[i]->name, n) || want[n] != ':')
			continue;
		for (int j = 0; j < cards[i]->nroutes; j++)
			if (!strcmp(cards[i]->routes[j].name, want + n + 1))
				return use_route(cards[i], &cards[i]->routes[j]);
	}
	for (int i = 0; i < nsinks; i++)
		if (!strcmp(sinks[i]->name, want))
			return make_default(sinks[i]);
	return false;
}

static bool change(const char *what, const char *value)
{
	uint8_t buf[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
	struct spa_pod_frame frame;
	float volumes[SPA_AUDIO_MAX_CHANNELS];
	Sink *s = nullptr;
	for (int i = 0; i < nsinks; i++)
		if (!strcmp(sinks[i]->name, current))
			s = sinks[i];
	if (!s)
		return false;
	int percent = (int)lround(cbrt(s->volume) * 100);
	if (!value) {
		printf("%c %d%%\n", s->mute ? 'M' : 'V', percent);
		return true;
	}
	spa_pod_builder_push_object(&b, &frame, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props);
	if (!strcmp(what, "mute")) {
		spa_pod_builder_add(&b, SPA_PROP_mute, SPA_POD_Bool(!strcmp(value, "toggle") ? !s->mute : !strcmp(value, "1")), 0);
	} else {
		char *end;
		int n = (int)strtol(value, &end, 10), count = s->nchannels ? s->nchannels : 1;
		if (end == value || *end++ != '%')
			return false;
		percent = SPA_CLAMP(*end == '+' ? percent + n : *end == '-' ? percent - n : n, 0, 100);
		for (int i = 0; i < count; i++)
			volumes[i] = powf(percent / 100.0f, 3);
		spa_pod_builder_add(&b, SPA_PROP_channelVolumes, SPA_POD_Array(sizeof(float), SPA_TYPE_Float, count, volumes), 0);
	}
	pw_node_set_param((struct pw_node *)s->proxy, SPA_PARAM_Props, 0, spa_pod_builder_pop(&b, &frame));
	return roundtrip();
}

int main(int argc, char *argv[])
{
	struct pw_context *context;
	struct spa_hook core_listener, registry_listener;
	bool setting = argc == 3 && !strcmp(argv[1], "set");

	bool changing = (argc == 2 || argc == 3) && (!strcmp(argv[1], "volume") || (argc == 3 && !strcmp(argv[1], "mute")));

	if (!setting && !changing && !(argc == 2 && !strcmp(argv[1], "list"))) {
		fprintf(stderr, "Usage: tinyhat-audio-output list | set OUTPUT | volume [N%%|N%%+|N%%-] | mute 0|1|toggle\n");
		return 2;
	}
	pw_init(&argc, &argv);
	if (!(loop = pw_main_loop_new(nullptr)) || !(context = pw_context_new(pw_main_loop_get_loop(loop), nullptr, 0)) ||
			!(core = pw_context_connect(context, nullptr, 0))) {
		fprintf(stderr, "tinyhat-audio-output: PipeWire is not running\n");
		return 1;
	}
	pw_core_add_listener(core, &core_listener, &core_events, nullptr);
	registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
	pw_registry_add_listener(registry, &registry_listener, &registry_events, nullptr);
	if (!roundtrip() || !roundtrip())
		return 1;
	if (changing)
		return !change(argv[1], argc == 3 ? argv[2] : nullptr);
	if (!setting) {
		list();
		return 0;
	}
	if (!set(argv[2])) {
		fprintf(stderr, "tinyhat-audio-output: could not switch to %s\n", argv[2]);
		return 1;
	}
	return 0;
}
