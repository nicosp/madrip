/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file template.h
 * Templates for file names (and any text made from tags), in foobar2000's
 * title formatting syntax, which Mp3tag largely shares and MusicBrainz
 * Picard's scripts derive from:
 *
 * - @c %field% is a tag's value, the name without case: @c %title%,
 *   @c %musicbrainz_albumid%.  A tag with several values gives them
 *   separated by ", ".  A tag that is missing gives "?".  Some names are
 *   foobar2000's, with its fall-backs:
 *   - @c %album artist%: ALBUMARTIST, else ARTIST, COMPOSER, PERFORMER;
 *   - @c %artist%: ARTIST, else ALBUMARTIST, COMPOSER, PERFORMER;
 *   - @c %tracknumber%: TRACKNUMBER in two digits ("07");
 *   - @c %totaltracks% and @c %totaldiscs%: TRACKTOTAL and DISCTOTAL.
 * - @c [...] keeps what is inside only if a field in it was found:
 *   <tt>[%discnumber%-]%tracknumber%</tt> gives "1-07", or "07".
 * - @c 'text' is text as it is, for the characters that mean something
 *   (<tt>% $ [ ] ( ) , '</tt>); @c '' is a quote.
 * - @c $function(arguments): see MADRIP_TEMPLATE_FUNCTIONS for the list.
 *   Each argument is itself a template.  A function, like a field, is
 *   "true" when the fields it used were found, which is what @c $if and
 *   @c [...] test.
 *
 * Differences from Picard: there, a missing tag is empty rather than "?",
 * there is no @c [...], and some functions and names differ.
 */

#ifndef MADRIP_TEMPLATE_H
#define MADRIP_TEMPLATE_H

#include <madrip/core.h>
#include <madrip/tags.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The functions templates know, as foobar2000 defines them. */
#define MADRIP_TEMPLATE_FUNCTIONS                                              \
    "$if(c,then[,else]) $if2(a,else) $if3(a,b,...,else) "                      \
    "$ifequal(n,m,then,else) $ifgreater(n,m,then,else) "                       \
    "$iflonger(s,n,then,else) $select(n,a,b,...) "                             \
    "$and(...) $or(...) $not(a) $xor(...) $greater(n,m) $longer(s,t) "         \
    "$strcmp(s,t) $stricmp(s,t) "                                              \
    "$add(n,...) $sub(n,...) $mul(n,...) $div(n,...) $mod(n,m) "               \
    "$min(n,...) $max(n,...) $num(n,len) "                                     \
    "$left(s,n) $cut(s,n) $right(s,n) $substr(s,from,to) $len(s) "             \
    "$pad(s,n[,c]) $pad_right(s,n[,c]) $padcut(s,n) $repeat(s,n) "             \
    "$insert(s,t,n) $replace(s,a,b,...) $trim(s) $lower(s) $upper(s) "         \
    "$caps(s) $caps2(s) $strchr(s,c) $strrchr(s,c) $strstr(s,t) "              \
    "$meta(name[,n]) $meta_sep(name,sep[,last]) $meta_num(name) "              \
    "$meta_test(name,...)"

/**
 * The file name madrip uses by default, as a template: a directory for the
 * album, named with its artist, title, first year, media, format, label
 * and catalog number, then the track (with the disc on releases of
 * several):
 * "Air - Moon Safari (1998) [CD FLAC] {Astralwerks CAR 6644-2}/07 - Title",
 * ".../2-07 - Title".  What is not known is left out: the year and the
 * label part, and the media is "CD".  Of several labels or catalog
 * numbers, the first; MusicBrainz's "[no label]" is none.  A disc no
 * database knows is "Unknown Artist - Unknown Album [DISCID] [CD FLAC]/07",
 * its MusicBrainz disc ID telling it from another such disc.
 */
#define MADRIP_TEMPLATE_DEFAULT                                                \
    "$if2(%album artist%,Unknown Artist) - "                                   \
    "$if2(%album%,Unknown Album '['%musicbrainz_discid%']')"                   \
    "[ '('$left($if2(%originaldate%,%date%),4)')']"                            \
    " '['$if2(%media%,CD)[ %format%]']'"                                       \
    "$if($and(%label%,$not($strcmp($meta(label,0),'[no label]'))),"            \
    " {$meta(label,0)[ $meta(catalognumber,0)]},"                              \
    "[ {$meta(catalognumber,0)}])/"                                            \
    "$if($greater(%totaldiscs%,1),%discnumber%-)%tracknumber%[ - %title%]"

/** The default name of a rip's cue sheet and log, without the extension,
 * next to its first track: "Unknown Artist - Unknown Album [DISCID]" for a
 * disc no database knows. */
#define MADRIP_TEMPLATE_ALBUM_DEFAULT                                          \
    "$if2(%album artist%,Unknown Artist) - "                                   \
    "$if2(%album%,Unknown Album '['%musicbrainz_discid%']')"

/** A parsed template. */
typedef struct madrip_template madrip_template;

/**
 * Parse @p text; a syntax error says where.  So does a function that is
 * not one of MADRIP_TEMPLATE_FUNCTIONS, or that is given too few or too
 * many arguments (at most 16), where foobar2000 would put
 * "[UNKNOWN FUNCTION]" in the text.  Errors: MADRIP_ERR_INVALID_ARGUMENT,
 * MADRIP_ERR_NO_MEMORY.
 * @return the template, which madrip_template_free() frees, or NULL: why
 *   in @p err.
 */
MADRIP_API madrip_template *madrip_template_parse(const char *text,
                                                  madrip_error *err);
/** Free @p tmpl; NULL does nothing. */
MADRIP_API void madrip_template_free(madrip_template *tmpl);

/** The text the template gives for @p tags (madrip_free() frees it). */
MADRIP_API madrip_status madrip_template_format(const madrip_template *tmpl,
                                                const madrip_tags *tags,
                                                char **text, madrip_error *err);

/**
 * A relative file path for @p tags, without an extension: '/' (or '\')
 * in the template separates directories, but in a tag's value is only a
 * character.  What file systems refuse becomes '_' (in values and in the
 * template's own text): <tt>/ \\ : * ? \" \< \> |</tt> and control
 * characters, a leading or trailing space, a trailing dot, "." and "..",
 * and Windows' reserved names (CON, NUL, COM1, ...).  Each part is cut
 * to 200 bytes, at a character boundary.  madrip_free() frees *@p path.
 */
MADRIP_API madrip_status madrip_template_path(const madrip_template *tmpl,
                                              const madrip_tags *tags,
                                              char **path, madrip_error *err);

/** Make the directories of the path @p file (UTF-8), as needed.  Errors:
 * MADRIP_ERR_PERMISSION, MADRIP_ERR_NOT_FOUND (a part of the path is a
 * file), MADRIP_ERR_WRITE. */
MADRIP_API madrip_status madrip_path_make_parents(const char *file,
                                                  madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
