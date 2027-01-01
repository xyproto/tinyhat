#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pipewire/impl.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/param.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

struct port {
	struct spa_list link;
	uint32_t id, node;
	bool out;
	char channel[12];
};

struct node {
	struct spa_list link;
	uint32_t id;
	int priority;
	bool device, out;
};

struct wire {
	struct spa_list link;
	struct pw_proxy *proxy;
	struct spa_hook listener;
	uint32_t from, to;
	bool wanted;
};

struct impl {
	struct pw_context *context;
	struct pw_core *core;
	struct pw_registry *registry;
	struct spa_hook module_listener, core_listener, registry_listener;
	struct spa_list nodes, ports, wires;
	struct spa_source *event;
};

static void wire_removed(void *data)
{
	struct wire *w = data;
	pw_proxy_destroy(w->proxy);
}

static void wire_destroyed(void *data)
{
	struct wire *w = data;
	spa_hook_remove(&w->listener);
	spa_list_remove(&w->link);
	free(w);
}

static void wire_error(void *data, int seq, int res, const char *message)
{
	pw_log_warn("could not connect two ports: %s", message);
	wire_removed(data);
}

static const struct pw_proxy_events wire_events = {
	PW_VERSION_PROXY_EVENTS,
	.destroy = wire_destroyed,
	.removed = wire_removed,
	.error = wire_error,
};

static void connect_ports(struct impl *m, uint32_t from, uint32_t to)
{
	struct wire *w;
	char o[16], i[16];
	spa_list_for_each(w, &m->wires, link)
		if (w->from == from && w->to == to) {
			w->wanted = true;
			return;
		}
	snprintf(o, sizeof o, "%u", from);
	snprintf(i, sizeof i, "%u", to);
	struct pw_properties *p = pw_properties_new(PW_KEY_LINK_OUTPUT_PORT, o, PW_KEY_LINK_INPUT_PORT, i, NULL);
	struct pw_proxy *proxy = pw_core_create_object(m->core, "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK, &p->dict, 0);
	pw_properties_free(p);
	w = proxy ? calloc(1, sizeof *w) : NULL;
	if (!w)
		return;
	w->proxy = proxy;
	w->from = from;
	w->to = to;
	w->wanted = true;
	spa_list_append(&m->wires, &w->link);
	pw_proxy_add_listener(proxy, &w->listener, &wire_events, w);
}

static int count(struct impl *m, uint32_t node, bool out)
{
	struct port *p;
	int n = 0;
	spa_list_for_each(p, &m->ports, link)
		n += p->node == node && p->out == out;
	return n;
}

static struct node *find_device(struct impl *m, bool out)
{
	struct node *n, *best = NULL;
	spa_list_for_each(n, &m->nodes, link)
		if (n->device && n->out == out && count(m, n->id, out) && (!best || n->priority > best->priority))
			best = n;
	return best;
}

static void connect_nodes(struct impl *m, struct node *from, struct node *to)
{
	struct port *o, *i;
	int outs = count(m, from->id, true), ins = count(m, to->id, false);
	spa_list_for_each(o, &m->ports, link) {
		if (o->node != from->id || !o->out)
			continue;
		bool found = false;
		spa_list_for_each(i, &m->ports, link)
			if (i->node == to->id && !i->out && (outs == 1 || ins == 1 || !strcmp(o->channel, i->channel))) {
				connect_ports(m, o->id, i->id);
				found = true;
			}
		if (found)
			continue;
		spa_list_for_each(i, &m->ports, link)
			if (i->node == to->id && !i->out)
				connect_ports(m, o->id, i->id);
	}
}

static void on_event(void *data, uint64_t unused)
{
	struct impl *m = data;
	struct node *n;
	struct wire *w, *s;
	if (!m->core)
		return;
	spa_list_for_each(w, &m->wires, link)
		w->wanted = false;
	spa_list_for_each(n, &m->nodes, link) {
		struct node *d = n->device ? NULL : find_device(m, !n->out);
		if (d)
			connect_nodes(m, n->out ? n : d, n->out ? d : n);
	}
	spa_list_for_each_safe(w, s, &m->wires, link)
		if (!w->wanted)
			pw_proxy_destroy(w->proxy);
}

static void free_node(struct node *n)
{
	spa_list_remove(&n->link);
	free(n);
}

static void use_stereo(struct pw_impl_node *node, bool out)
{
	uint8_t space[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(space, sizeof space);
	struct spa_audio_info_raw info = SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_F32P, .rate = 22050, .channels = 2,
		.position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR });
	struct spa_pod *format = spa_format_audio_raw_build(&b, SPA_PARAM_Format, &info);
	struct spa_pod *param = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamPortConfig, SPA_PARAM_PortConfig,
		SPA_PARAM_PORT_CONFIG_direction, SPA_POD_Id(out ? SPA_DIRECTION_OUTPUT : SPA_DIRECTION_INPUT),
		SPA_PARAM_PORT_CONFIG_mode, SPA_POD_Id(SPA_PARAM_PORT_CONFIG_MODE_dsp),
		SPA_PARAM_PORT_CONFIG_format, SPA_POD_Pod(format));
	int res = pw_impl_node_set_param(node, SPA_PARAM_PortConfig, 0, param);
	if (res < 0)
		pw_log_warn("could not set up a sound device: %s", spa_strerror(res));
}

static void add_node(struct impl *m, uint32_t id, const struct spa_dict *props)
{
	const char *class = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
	struct pw_global *g = class ? pw_context_find_global(m->context, id) : NULL;
	if (!g || !pw_global_is_type(g, PW_TYPE_INTERFACE_Node))
		return;
	struct pw_impl_node *node = pw_global_get_object(g);
	const char *want = pw_properties_get(pw_impl_node_get_properties(node), PW_KEY_NODE_AUTOCONNECT);
	bool device = !strcmp(class, "Audio/Sink") || !strcmp(class, "Audio/Source");
	bool out = !strcmp(class, "Audio/Source") || !strcmp(class, "Stream/Output/Audio");
	if (!device && ((!out && strcmp(class, "Stream/Input/Audio")) || !want || !spa_atob(want)))
		return;
	struct node *n = calloc(1, sizeof *n);
	if (!n)
		return;
	n->id = id;
	n->device = device;
	const char *priority = spa_dict_lookup(props, PW_KEY_PRIORITY_SESSION);
	n->priority = priority ? atoi(priority) : 0;
	n->out = out;
	spa_list_append(&m->nodes, &n->link);
	if (device)
		use_stereo(node, out);
}

static void add_port(struct impl *m, uint32_t id, const struct spa_dict *props)
{
	const char *node = spa_dict_lookup(props, PW_KEY_NODE_ID), *direction = spa_dict_lookup(props, PW_KEY_PORT_DIRECTION);
	const char *monitor = spa_dict_lookup(props, PW_KEY_PORT_MONITOR), *channel = spa_dict_lookup(props, PW_KEY_AUDIO_CHANNEL);
	if (!node || !direction || (monitor && spa_atob(monitor)))
		return;
	struct port *p = calloc(1, sizeof *p);
	if (!p)
		return;
	p->id = id;
	p->node = (uint32_t)strtoul(node, NULL, 10);
	p->out = !strcmp(direction, "out");
	snprintf(p->channel, sizeof p->channel, "%s", channel ? channel : "");
	spa_list_append(&m->ports, &p->link);
	pw_loop_signal_event(pw_context_get_main_loop(m->context), m->event);
}

static void registry_global(void *data, uint32_t id, uint32_t permissions, const char *type, uint32_t version, const struct spa_dict *props)
{
	if (!props)
		return;
	if (!strcmp(type, PW_TYPE_INTERFACE_Node))
		add_node(data, id, props);
	else if (!strcmp(type, PW_TYPE_INTERFACE_Port))
		add_port(data, id, props);
}

static void registry_remove(void *data, uint32_t id)
{
	struct impl *m = data;
	struct node *n, *s;
	struct port *p, *t;
	spa_list_for_each_safe(n, s, &m->nodes, link)
		if (n->id == id)
			free_node(n);
	spa_list_for_each_safe(p, t, &m->ports, link)
		if (p->id == id) {
			spa_list_remove(&p->link);
			free(p);
			pw_loop_signal_event(pw_context_get_main_loop(m->context), m->event);
		}
}

static const struct pw_registry_events registry_events = {
	PW_VERSION_REGISTRY_EVENTS,
	.global = registry_global,
	.global_remove = registry_remove,
};

static void core_destroyed(void *data)
{
	struct impl *m = data;
	spa_hook_remove(&m->core_listener);
	m->core = NULL;
}

static const struct pw_proxy_events core_events = {
	PW_VERSION_PROXY_EVENTS,
	.destroy = core_destroyed,
};

static void module_destroy(void *data)
{
	struct impl *m = data;
	struct node *n, *s;
	struct port *p, *t;
	spa_hook_remove(&m->module_listener);
	spa_list_for_each_safe(n, s, &m->nodes, link)
		free_node(n);
	spa_list_for_each_safe(p, t, &m->ports, link)
		free(p);
	if (m->registry)
		pw_proxy_destroy((struct pw_proxy *)m->registry);
	if (m->core)
		pw_core_disconnect(m->core);
	if (m->event)
		pw_loop_destroy_source(pw_context_get_main_loop(m->context), m->event);
	free(m);
}

static const struct pw_impl_module_events module_events = {
	PW_VERSION_IMPL_MODULE_EVENTS,
	.destroy = module_destroy,
};

SPA_EXPORT int pipewire__module_init(struct pw_impl_module *module, const char *args)
{
	struct impl *m = calloc(1, sizeof *m);
	if (!m)
		return -errno;
	m->context = pw_impl_module_get_context(module);
	spa_list_init(&m->nodes);
	spa_list_init(&m->ports);
	spa_list_init(&m->wires);
	m->event = pw_loop_add_event(pw_context_get_main_loop(m->context), on_event, m);
	m->core = m->event ? pw_context_connect_self(m->context, NULL, 0) : NULL;
	if (!m->core) {
		int res = -errno;
		if (m->event)
			pw_loop_destroy_source(pw_context_get_main_loop(m->context), m->event);
		free(m);
		return res;
	}
	pw_proxy_add_listener((struct pw_proxy *)m->core, &m->core_listener, &core_events, m);
	m->registry = pw_core_get_registry(m->core, PW_VERSION_REGISTRY, 0);
	pw_registry_add_listener(m->registry, &m->registry_listener, &registry_events, m);
	pw_impl_module_add_listener(module, &m->module_listener, &module_events, m);
	return 0;
}
