/* Value checks of POST /api/settings, through the real route and settings.c. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "fan_control.h"
#include "http/auth.h"
#include "http/routes/routes_settings.h"
#include "settings.h"

/* A settings backend that only counts, or fails, the saves. */
static int saves, save_rc, restarts;

static int store_load(struct settings_store *cs, const struct settings_load_arg *arg)
{
	return 0;
}

static int store_save(struct settings_store *cs, const char *name, const char *value,
		      size_t val_len)
{
	saves++;
	return save_rc;
}

static const struct settings_store_itf store_itf = {
	.csi_load = store_load,
	.csi_save = store_save,
};
static struct settings_store store = { .cs_itf = &store_itf };

int settings_backend_init(void)
{
	settings_src_register(&store);
	settings_dst_register(&store);
	return 0;
}

int http_check_auth(struct http_client_ctx *client) { return 0; }
void http_send_auth_required_response(struct http_response_ctx *response_ctx) { }
void http_send_auth_required_h2(struct http_client_ctx *client) { }
void restart_http_server(void) { restarts++; }
int fan_control_apply_hw_config(void) { return 0; }

static struct openjbod_settings defaults;
static char reply[2048];

static enum http_status request(enum http_method method, const char *body)
{
	struct http_client_ctx client = { .method = method };
	struct http_request_ctx req = {
		.data = (uint8_t *)body,
		.data_len = strlen(body),
	};
	struct http_response_ctx resp = { .status = HTTP_200_OK };

	zassert_ok(settings_resource_detail.cb(&client, HTTP_SERVER_DATA_FINAL, &req, &resp,
					       NULL));
	zassert_not_null(resp.body);
	zassert_true(resp.body_len < sizeof(reply));
	memcpy(reply, resp.body, resp.body_len);
	reply[resp.body_len] = '\0';
	return resp.status;
}

static void accepts(const char *body)
{
	zassert_equal(request(HTTP_POST, body), HTTP_200_OK, "%s", body);
}

/* A 400 naming the section, with nothing saved, changed or restarted. */
static void rejects(const char *body, const char *section)
{
	struct openjbod_settings before = *openjbod_settings_get();
	int saves_before = saves, restarts_before = restarts;
	char want[80];

	snprintf(want, sizeof(want),
		 "{\"status\":\"settings_error\",\"error\":\"Invalid %s settings\"}", section);
	zassert_equal(request(HTTP_POST, body), HTTP_400_BAD_REQUEST, "%s", body);
	zassert_str_equal(reply, want, "%s", body);
	zassert_mem_equal(openjbod_settings_get(), &before, sizeof(before), "%s", body);
	zassert_equal(saves, saves_before, "%s", body);
	zassert_equal(restarts, restarts_before, "%s", body);
}

static void *init(void)
{
	zassert_ok(settings_subsys_init());
	defaults = *openjbod_settings_get();
	return NULL;
}

static void reset(void *fixture)
{
	*openjbod_settings_get() = defaults;
	saves = 0;
	save_rc = 0;
	restarts = 0;
}

/* wrap is the size of the destination type, 0 where int32 cannot wrap into range. */
static const struct {
	const char *section, *name;
	int32_t min, max, wrap;
} fields[] = {
	{ "network", "ipv6_prefix_length", 1, 128, 256 },
	{ "power", "on_boot_delay", 0, 4294967, 0 },
	{ "power", "follow_usb_delay", 0, 4294967, 0 },
	{ "http", "http_port", 1, 65535, 65536 },
	{ "http", "https_port", 1, 65535, 65536 },
	{ "environment", "fan_external_timeout_s", 0, 86400, 0 },
	{ "environment", "fan_update_interval_ms", 1000, INT32_MAX, 0 },
	{ "environment", "fan_hysteresis_percent", 0, 100, 256 },
	{ "environment", "primary_temp_source", 0, 1, 256 },
	{ "environment", "fan_pwm_base_hz", 0, INT32_MAX, 0 },
	{ "environment", "fan_pwm_divide", 1, 255, 256 },
	{ "environment", "fan_tach_pulses_per_rev", 1, 4, 256 },
	{ "environment", "fan_min_drive_percent", 0, 100, 256 },
};

static const char *field_body(size_t i, int32_t value)
{
	static char body[80];

	snprintf(body, sizeof(body), "{\"%s\":{\"%s\":%d}}", fields[i].section, fields[i].name,
		 value);
	return body;
}

ZTEST(settings_validation, test_range_edges_are_saved)
{
	ARRAY_FOR_EACH(fields, i) {
		const int32_t edges[] = { fields[i].min, fields[i].max };

		ARRAY_FOR_EACH(edges, j) {
			char want[48];

			reset(NULL);
			accepts(field_body(i, edges[j]));
			zassert_equal(request(HTTP_GET, ""), HTTP_200_OK);
			snprintf(want, sizeof(want), "\"%s\":%d", fields[i].name, edges[j]);
			zassert_not_null(strstr(reply, want), "%s", want);
		}
	}
}

ZTEST(settings_validation, test_outside_the_range_is_rejected)
{
	ARRAY_FOR_EACH(fields, i) {
		rejects(field_body(i, fields[i].min - 1), fields[i].section);
		rejects(field_body(i, -1), fields[i].section);
		rejects(field_body(i, INT32_MIN), fields[i].section);
		if (fields[i].max < INT32_MAX) {
			rejects(field_body(i, fields[i].max + 1), fields[i].section);
		}
	}
}

ZTEST(settings_validation, test_values_that_wrap_into_range_are_rejected)
{
	ARRAY_FOR_EACH(fields, i) {
		if (fields[i].wrap != 0) {
			rejects(field_body(i, fields[i].min + fields[i].wrap), fields[i].section);
			rejects(field_body(i, fields[i].max - fields[i].wrap), fields[i].section);
		}
	}
	/* The step fields: 259 narrows to 3 edges, 258 to range x2. */
	rejects("{\"environment\":{\"fan_tach_edges\":259}}", "environment");
	rejects("{\"environment\":{\"fan_tach_range\":258}}", "environment");
}

ZTEST(settings_validation, test_step_fields)
{
	static const int edges[] = { 0, 3, 5, 7, 9 }, ranges[] = { 1, 2, 4, 8 };
	char body[64];

	for (int v = 0; v <= 10; v++) {
		bool edges_ok = false, range_ok = false;

		ARRAY_FOR_EACH(edges, i) {
			edges_ok |= edges[i] == v;
		}
		ARRAY_FOR_EACH(ranges, i) {
			range_ok |= ranges[i] == v;
		}
		snprintf(body, sizeof(body), "{\"environment\":{\"fan_tach_edges\":%d}}", v);
		edges_ok ? accepts(body) : rejects(body, "environment");
		snprintf(body, sizeof(body), "{\"environment\":{\"fan_tach_range\":%d}}", v);
		range_ok ? accepts(body) : rejects(body, "environment");
	}
}

ZTEST(settings_validation, test_ports_must_differ_when_both_servers_run)
{
	rejects("{\"http\":{\"http_port\":443}}", "http");
	accepts("{\"http\":{\"http_port\":443,\"enable_http\":false}}");
	reset(NULL);
	accepts("{\"http\":{\"http_port\":443,\"enable_https\":false}}");
	rejects("{\"http\":{\"enable_https\":true}}", "http");
	accepts("{\"http\":{\"enable_https\":true,\"https_port\":8443}}");
}

ZTEST(settings_validation, test_one_server_must_stay_enabled)
{
	rejects("{\"http\":{\"enable_http\":false,\"enable_https\":false}}", "http");
	accepts("{\"http\":{\"enable_http\":false}}");
	rejects("{\"http\":{\"enable_https\":false}}", "http");
	accepts("{\"http\":{\"enable_http\":true,\"enable_https\":false}}");
	rejects("{\"http\":{\"enable_http\":false}}", "http");
}

static const char *network_body(const char *name, const char *value)
{
	static char body[128];

	snprintf(body, sizeof(body), "{\"network\":{\"%s\":\"%s\"}}", name, value);
	return body;
}

ZTEST(settings_validation, test_ipv4_addresses)
{
	static const char *const names[] = { "ip_addr", "gw_addr", "ip_mask", "dns1" };
	/* The last one is valid once cut to the size of the field. */
	static const char *const bad[] = { "router", "192.168.1", "192.168.1.", "192.168.1.256",
					   "192.168.1.1.1", "192.168.1.1/24", " 192.168.1.1",
					   "fe80::1", "255.255.255.2550" };

	ARRAY_FOR_EACH(names, i) {
		ARRAY_FOR_EACH(bad, j) {
			rejects(network_body(names[i], bad[j]), "network");
		}
		accepts(network_body(names[i], "255.255.255.252"));
		accepts(network_body(names[i], ""));
	}
}

ZTEST(settings_validation, test_ipv6_addresses)
{
	static const char *const names[] = { "ipv6_addr", "ipv6_gateway", "ipv6_dns1" };
	static const char *const bad[] = { "router", "192.168.1.1", "fe80", "1:2:3:4:5:6:7",
					   "fe80::1/64", "fe80::1%eth0",
					   "0000:0000:0000:0000:0000:ffff:192.168.100.1000" };

	ARRAY_FOR_EACH(names, i) {
		ARRAY_FOR_EACH(bad, j) {
			rejects(network_body(names[i], bad[j]), "network");
		}
		accepts(network_body(names[i], "2001:db8::1"));
		accepts(network_body(names[i], "0000:0000:0000:0000:0000:ffff:192.168.100.100"));
		accepts(network_body(names[i], ""));
	}
}

ZTEST(settings_validation, test_netmask_has_no_gaps)
{
	static const char *const good[] = { "255.255.255.255", "255.255.255.128", "255.255.0.0",
					    "128.0.0.0" };
	static const char *const bad[] = { "255.0.255.0", "255.255.255.1", "0.0.0.255",
					   "192.168.1.1" };

	ARRAY_FOR_EACH(good, i) {
		accepts(network_body("ip_mask", good[i]));
	}
	ARRAY_FOR_EACH(bad, i) {
		rejects(network_body("ip_mask", bad[i]), "network");
	}
}

ZTEST(settings_validation, test_static_netmask_fits_the_address)
{
	accepts("{\"network\":{\"ip_method\":\"static\",\"ip_addr\":\"192.168.1.127\","
		"\"ip_mask\":\"255.255.255.0\"}}");
	rejects(network_body("ip_mask", "255.255.255.128"), "network");
	rejects(network_body("ip_mask", "255.255.255.255"), "network");
	rejects(network_body("ip_mask", "0.0.0.0"), "network");
	rejects(network_body("ip_addr", "192.168.1.255"), "network");
}

ZTEST(settings_validation, test_static_needs_an_address)
{
	accepts("{\"network\":{\"ip_method\":\"static\",\"gw_addr\":\"\",\"dns1\":\"\"}}");
	rejects(network_body("ip_addr", ""), "network");
	rejects(network_body("ip_mask", ""), "network");
	/* What the web UI posts for DHCP. */
	accepts("{\"network\":{\"ip_method\":\"dhcp\",\"ip_addr\":\"\",\"ip_mask\":\"\"}}");
	rejects(network_body("ip_method", "static"), "network");

	rejects(network_body("ipv6_mode", "static"), "network");
	accepts(network_body("ipv6_mode", "slaac"));
	accepts("{\"network\":{\"ipv6_mode\":\"static\",\"ipv6_addr\":\"2001:db8::1\"}}");
	rejects(network_body("ipv6_addr", ""), "network");
}

#define CURVE(t0, p0, t1, p1, t2, p2, t3, p3, t4, p4)                                              \
	"{\"environment\":{\"fan_curve\":["                                                       \
	"{\"temperature\":" #t0 ",\"fan_percent\":" #p0 "},"                                      \
	"{\"temperature\":" #t1 ",\"fan_percent\":" #p1 "},"                                      \
	"{\"temperature\":" #t2 ",\"fan_percent\":" #p2 "},"                                      \
	"{\"temperature\":" #t3 ",\"fan_percent\":" #p3 "},"                                      \
	"{\"temperature\":" #t4 ",\"fan_percent\":" #p4 "}]}}"

ZTEST(settings_validation, test_fan_curve)
{
	/* The web UI's limits, a falling percentage, and a step at 40 C. */
	accepts(CURVE(-40, 0, 0.5, 20, 40, 40, 50, 70, 125, 100));
	accepts(CURVE(20, 100, 30, 80, 40, 40, 50, 20, 60, 0));
	accepts(CURVE(20, 0, 30, 20, 40, 40, 40, 70, 60, 100));

	rejects(CURVE(20, 0, 30, 20, 40, 40, 39.9, 70, 60, 100), "environment");
	rejects(CURVE(30, 0, 20, 20, 40, 40, 50, 70, 60, 100), "environment");
	rejects(CURVE(20, 0, 30, 20, 40, 40, 50, 70, 49, 100), "environment");
	rejects(CURVE(20, 101, 30, 20, 40, 40, 50, 70, 60, 100), "environment");
	rejects(CURVE(20, 0, 30, 20, 40, 40, 50, 70, 60, 101), "environment");
	rejects(CURVE(20, 0, 30, 256, 40, 40, 50, 70, 60, 100), "environment");
	rejects(CURVE(20, 0, 30, 20, 40, -1, 50, 70, 60, 100), "environment");
	/* The JSON library parses these as floats. */
	rejects(CURVE(20, 0, NaN, 20, 40, 40, 50, 70, 60, 100), "environment");
	rejects(CURVE(20, 0, 30, 20, 40, 40, 50, 70, Infinity, 100), "environment");
}

ZTEST(settings_validation, test_one_bad_section_saves_none)
{
	static const struct {
		const char *section, *good, *bad;
	} parts[] = {
		{ "network", "{\"hostname\":\"new\"}",
		  "{\"hostname\":\"new\",\"ipv6_prefix_length\":0}" },
		{ "power", "{\"on_boot\":true}", "{\"on_boot\":true,\"on_boot_delay\":-1}" },
		{ "http", "{\"http_port\":8080}", "{\"http_port\":65616}" },
		{ "environment", "{\"fan_hysteresis_percent\":7}",
		  "{\"fan_hysteresis_percent\":7,\"fan_update_interval_ms\":0}" },
	};
	char body[160];

	ARRAY_FOR_EACH(parts, bad) {
		ARRAY_FOR_EACH(parts, good) {
			if (good == bad) {
				continue;
			}
			snprintf(body, sizeof(body), "{\"%s\":%s,\"%s\":%s}",
				 parts[good].section, parts[good].good,
				 parts[bad].section, parts[bad].bad);
			rejects(body, parts[bad].section);
			snprintf(body, sizeof(body), "{\"%s\":%s,\"console\":{\"usb_enabled\":false}}",
				 parts[bad].section, parts[bad].bad);
			rejects(body, parts[bad].section);
		}
	}

	accepts("{\"network\":{\"hostname\":\"new\"},\"http\":{\"http_port\":8080}}");
	zassert_str_equal(openjbod_settings_get()->network.hostname, "new");
	zassert_equal(openjbod_settings_get()->http.http_port, 8080);
	zassert_equal(saves, 2);
	zassert_equal(restarts, 1);
}

/* What each web UI page does: read all settings, post one section back. */
ZTEST(settings_validation, test_defaults_round_trip)
{
	static const char *const sections[] = { "network", "power", "http", "environment",
						"console" };
	static char body[1024];

	ARRAY_FOR_EACH(sections, i) {
		char key[24];
		const char *start, *end;
		int depth = 0;

		zassert_equal(request(HTTP_GET, ""), HTTP_200_OK);
		snprintf(key, sizeof(key), "\"%s\":{", sections[i]);
		start = strstr(reply, key);
		zassert_not_null(start, "%s", key);
		end = start + strlen(key) - 1;
		do {
			depth += (*end == '{') - (*end == '}');
			end++;
		} while (depth > 0);
		snprintf(body, sizeof(body), "{%.*s}", (int)(end - start), start);
		accepts(body);
	}
	zassert_equal(saves, 0);
	zassert_mem_equal(openjbod_settings_get(), &defaults, sizeof(defaults));
}

ZTEST(settings_validation, test_partial_post_keeps_the_rest)
{
	struct openjbod_settings want = defaults;

	want.environment.fan_update_interval_ms = 2000;
	accepts("{\"environment\":{\"fan_update_interval_ms\":2000}}");
	zassert_mem_equal(openjbod_settings_get(), &want, sizeof(want));
	zassert_equal(saves, 1);
}

/* A value stored before these checks existed blocks its own section until it is
 * replaced, and no other section. */
ZTEST(settings_validation, test_bad_stored_values_can_be_replaced)
{
	/* UINT32_MAX is what a posted -1 used to store. */
	static const uint32_t stored[] = { 0, UINT32_MAX };
	struct environment_settings *env = &openjbod_settings_get()->environment;

	ARRAY_FOR_EACH(stored, i) {
		reset(NULL);
		env->fan_update_interval_ms = stored[i];
		accepts("{\"power\":{\"on_boot\":true}}");
		rejects("{\"environment\":{\"fan_hysteresis_percent\":7}}", "environment");
		accepts("{\"environment\":{\"fan_update_interval_ms\":5000}}");
		zassert_equal(env->fan_update_interval_ms, 5000);
	}

	env->fan_update_interval_ms = 0;
	env->fan_curve[2].fan_percent = 200;
	rejects("{\"environment\":{\"fan_update_interval_ms\":5000}}", "environment");
	accepts("{\"environment\":{\"fan_update_interval_ms\":5000,\"fan_curve\":["
		"{\"fan_percent\":0},{\"fan_percent\":20},{\"fan_percent\":40}]}}");

	openjbod_settings_get()->http.https_port = 80;
	accepts("{\"http\":{\"https_port\":443}}");
}

/* The shell and calibration save through the setters. */
ZTEST(settings_validation, test_setters_check_too)
{
	struct openjbod_settings s = defaults;

	s.environment.fan_update_interval_ms = 0;
	zassert_equal(openjbod_settings_set_environment(&s.environment), -EINVAL);
	s.http.http_port = s.http.https_port;
	zassert_equal(openjbod_settings_set_http(&s.http), -EINVAL);
	s.power.on_boot_delay = UINT32_MAX;
	zassert_equal(openjbod_settings_set_power(&s.power), -EINVAL);
	s.http = defaults.http;
	s.http.enable_http = s.http.enable_https = false;
	zassert_equal(openjbod_settings_set_http(&s.http), -EINVAL);
	s.network.ipv6_prefix_length = 129;
	zassert_equal(openjbod_settings_set_network(&s.network), -EINVAL);
	s.network = defaults.network;
	strcpy(s.network.gw_addr, "192.168.1");
	zassert_equal(openjbod_settings_set_network(&s.network), -EINVAL);
	zassert_equal(saves, 0);
}

ZTEST(settings_validation, test_failed_save_is_still_a_500)
{
	save_rc = -EIO;
	zassert_equal(request(HTTP_POST, "{\"power\":{\"on_boot\":true}}"),
		      HTTP_500_INTERNAL_SERVER_ERROR);
	zassert_str_equal(reply, "{\"status\":\"settings_error\","
				 "\"error\":\"Failed to save settings\"}");
}

ZTEST_SUITE(settings_validation, NULL, init, reset, NULL, NULL);
