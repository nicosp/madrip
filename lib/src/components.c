/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The libraries libmadrip uses, and their versions as they say them:
 * not itself, which is madrip's (madrip_version()).
 */

#include <stdio.h>
#include <string.h>

#include <cjson/cJSON.h>
#include <ebur128.h>

#ifdef MADRIP_HAVE_FLAC
#include <FLAC/format.h>
#endif
#ifdef MADRIP_HAVE_MP3
#include <lame/lame.h>
#endif
#ifdef MADRIP_HAVE_WAVPACK
#ifdef MADRIP_WAVPACK_SUBDIR
#include <wavpack/wavpack.h>
#else
#include <wavpack.h>
#endif
#endif
#ifdef MADRIP_HAVE_CURL
#include <curl/curl.h>
#endif
#ifdef MADRIP_HAVE_OPUS
#include <opus.h>
#include <opusenc.h>
#endif

#include "internal.h"
#include <madrip/core.h>

typedef void (*version_fn)(char *out, size_t size);

static void v_libcdio(char *out, size_t size)
{
    /* "2.3.0 x86_64-pc-linux-gnu": the version, then the build. */
    snprintf(out, size, "%.*s", (int)strcspn(cdio_version_string, " "),
             cdio_version_string);
}

static void v_paranoia(char *out, size_t size)
{
    /* "10.2+2.0.2 ...", as libcdio-paranoia says it. */
    const char *v = cdio_cddap_version();
    snprintf(out, size, "%.*s", (int)strcspn(v, " "), v);
}

static void v_ebur128(char *out, size_t size)
{
    int major = 0, minor = 0, patch = 0;
    ebur128_get_version(&major, &minor, &patch);
    snprintf(out, size, "%d.%d.%d", major, minor, patch);
}

static void v_cjson(char *out, size_t size)
{
    snprintf(out, size, "%s", cJSON_Version());
}

#ifdef MADRIP_HAVE_FLAC
static void v_flac(char *out, size_t size)
{
    snprintf(out, size, "%s", FLAC__VERSION_STRING);
}
#endif

#ifdef MADRIP_HAVE_WAVPACK
static void v_wavpack(char *out, size_t size)
{
    snprintf(out, size, "%s", WavpackGetLibraryVersionString());
}
#endif

#ifdef MADRIP_HAVE_MP3
static void v_lame(char *out, size_t size)
{
    snprintf(out, size, "%s", get_lame_version());
}
#endif

#ifdef MADRIP_HAVE_OPUS
static void v_opus(char *out, size_t size)
{
    /* "libopus 1.6.1": the version alone. */
    const char *v = opus_get_version_string();
    const char *space = strchr(v, ' ');
    snprintf(out, size, "%s", space ? space + 1 : v);
}

static void v_opusenc(char *out, size_t size)
{
    const char *v = ope_get_version_string();
    const char *space = strchr(v, ' ');
    snprintf(out, size, "%s", space ? space + 1 : v);
}
#endif

#ifdef MADRIP_HAVE_UDEV
static void v_udev(char *out, size_t size)
{
    /* It has no call that says: as built. */
    snprintf(out, size, "%s", MADRIP_UDEV_VERSION);
}
#endif

#ifdef MADRIP_HAVE_CURL
static void v_curl(char *out, size_t size)
{
    /* With its TLS library, which says where the HTTPS comes from. */
    const curl_version_info_data *v = curl_version_info(CURLVERSION_NOW);
    if (v->ssl_version && *v->ssl_version)
        snprintf(out, size, "%s (%s)", v->version, v->ssl_version);
    else
        snprintf(out, size, "%s", v->version);
}
#endif

static const struct {
    const char *name;
    const char *license;
    version_fn version;
} components[] = {
    {"libcdio", "GPL-3.0-or-later", v_libcdio},
    {"libcdio-paranoia", "GPL-3.0-or-later", v_paranoia},
#ifdef MADRIP_HAVE_FLAC
    {"libFLAC", "BSD-3-Clause", v_flac},
#endif
#ifdef MADRIP_HAVE_WAVPACK
    {"WavPack", "BSD-3-Clause", v_wavpack},
#endif
#ifdef MADRIP_HAVE_OPUS
    {"libopus", "BSD-3-Clause", v_opus},
    {"libopusenc", "BSD-3-Clause", v_opusenc},
#endif
#ifdef MADRIP_HAVE_MP3
    {"LAME", "LGPL-2.0-or-later", v_lame},
#endif
    {"libebur128", "MIT", v_ebur128},
    {"cJSON", "MIT", v_cjson},
#ifdef MADRIP_HAVE_CURL
    {"libcurl", "curl", v_curl},
#endif
#ifdef MADRIP_HAVE_UDEV
    {"libudev", "LGPL-2.1-or-later", v_udev},
#endif
};

#define COMPONENT_COUNT (sizeof(components) / sizeof(components[0]))

/* Each one's, its version as the library says it, made once. */
static madrip_component table[COMPONENT_COUNT ? COMPONENT_COUNT : 1];
static madrip_once table_once = MADRIP_ONCE_INIT;

static void fill_table(void)
{
    for (size_t i = 0; i < COMPONENT_COUNT; i++) {
        table[i].size = sizeof(table[i]);
        table[i].name = components[i].name;
        table[i].license = components[i].license;
        components[i].version(table[i].version, sizeof(table[i].version));
    }
}

const madrip_component *madrip_component_get(size_t index)
{
    if (index >= COMPONENT_COUNT)
        return NULL;
    madrip_call_once(&table_once, fill_table);
    return &table[index];
}
