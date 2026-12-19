/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Templates: foobar2000's title formatting, and making paths of them.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* rmdir */
#endif

#include <ctype.h>
#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip/madrip.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static madrip_tags *tags;

/* @tmpl gives @want for the tags (as text, or as a path). */
static void expect(const char *tmpl, const char *want, bool path)
{
    madrip_error err;
    madrip_template *t = NULL;
    if (!(t = madrip_template_parse(tmpl, &err))) {
        fprintf(stderr, "%s: %s\n", tmpl, err.message);
        failures++;
        return;
    }
    char *got = NULL;
    madrip_status st = path ? madrip_template_path(t, tags, &got, &err)
                            : madrip_template_format(t, tags, &got, &err);
    if (st != MADRIP_OK || strcmp(got, want) != 0) {
        fprintf(stderr, "%s gives \"%s\", not \"%s\"\n", tmpl,
                got ? got : err.message, want);
        failures++;
    }
    madrip_free(got);
    madrip_template_free(t);
}

#define TEXT(t, w) expect((t), (w), false)
#define PATH(t, w) expect((t), (w), true)

static void bad(const char *tmpl, const char *where)
{
    madrip_error err;
    madrip_template *t = NULL;
    CHECK(!(t = madrip_template_parse(tmpl, &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(t == NULL);
    /* Each kind of mistake its code, in every language. */
    CHECK(err.code >= MADRIP_E_TEMPLATE_UNMATCHED &&
          err.code <= MADRIP_E_TEMPLATE_ODD_ARGUMENTS);
    if (!strstr(err.message, where)) {
        fprintf(stderr, "%s: \"%s\" does not say \"%s\"\n", tmpl, err.message,
                where);
        failures++;
    }
}

int main(void)
{
    tags = madrip_tags_new(NULL);
    madrip_tags_set(tags, "TITLE", "Mr Z.", NULL);
    madrip_tags_set(tags, "ARTIST", "Five", NULL);
    madrip_tags_set(tags, "ALBUM", "Invincible", NULL);
    madrip_tags_set(tags, "TRACKNUMBER", "7", NULL);
    madrip_tags_set(tags, "TRACKTOTAL", "12", NULL);
    madrip_tags_set(tags, "DISCNUMBER", "1", NULL);
    madrip_tags_set(tags, "DISCTOTAL", "1", NULL);
    madrip_tags_set(tags, "DATE", "1999-11-08", NULL);
    madrip_tags_add(tags, "GENRE", "Pop", NULL);
    madrip_tags_add(tags, "GENRE", "Dance", NULL);

    /* Fields. */
    TEXT("%title%", "Mr Z.");
    TEXT("%TITLE% by %Artist%", "Mr Z. by Five");
    TEXT("%tracknumber%/%totaltracks%", "07/12");
    TEXT("%totaldiscs%", "1");
    TEXT("%genre%", "Pop, Dance");
    TEXT("%comment%", "?");
    /* %album artist% falls back to the artist; %artist% to the album's. */
    TEXT("%album artist%", "Five");
    madrip_tags_set(tags, "ALBUMARTIST", "Various Artists", NULL);
    TEXT("%album artist% / %artist%", "Various Artists / Five");
    madrip_tags_set(tags, "ARTIST", NULL, NULL);
    TEXT("%artist%", "Various Artists");
    madrip_tags_set(tags, "ARTIST", "Five", NULL);
    madrip_tags_set(tags, "ALBUMARTIST", NULL, NULL);

    /* [...] keeps what is inside only if a field in it was found. */
    TEXT("[%comment% - ]%title%", "Mr Z.");
    TEXT("[%artist% - ]%title%", "Five - Mr Z.");
    TEXT("[text alone]x", "x");
    TEXT("[[%comment%]%title%]", "Mr Z.");
    /* The inner section makes the outer true; the missing field inside
     * it still shows as "?", as in foobar2000. */
    TEXT("[%comment%[%title%]]", "?Mr Z.");
    /* Brackets are syntax: around no field they are false, and empty. */
    TEXT("[$pad(ab,5)]x", "x");

    /* Quotes. */
    TEXT("'%title%' is %title%", "%title% is Mr Z.");
    TEXT("it''s", "it's");
    TEXT("'[$]'", "[$]");

    /* Control. */
    TEXT("$if(%comment%,yes,no)", "no");
    TEXT("$if(%title%,yes,no)", "yes");
    TEXT("$if(%comment%,yes)", "");
    TEXT("$if2(%comment%,none)", "none");
    TEXT("$if2(%title%,none)", "Mr Z.");
    TEXT("$if3(%comment%,%label%,%album%,x)", "Invincible");
    TEXT("$if3(%comment%,%label%,last)", "last");
    TEXT("$ifequal(%tracknumber%,7,seven,other)", "seven");
    TEXT("$ifgreater(%totaltracks%,10,long,short)", "long");
    TEXT("$iflonger(%title%,3,long,short)", "long");
    TEXT("$select(2,a,b,c)", "b");
    TEXT("$select(5,a,b,c)", "");
    TEXT("$if($and(%title%,%album%),both)", "both");
    TEXT("$if($and(%title%,%comment%),both,not)", "not");
    TEXT("$if($or(%comment%,%album%),one)", "one");
    TEXT("$if($not(%comment%),none)", "none");
    TEXT("$if($xor(%title%,%comment%),just one)", "just one");
    TEXT("$if($greater(%totaltracks%,9),many)", "many");
    TEXT("$if($greater(%totaldiscs%,1),%discnumber%-)%tracknumber%", "07");
    TEXT("$if($strcmp(%artist%,Five),same)", "same");
    TEXT("$if($stricmp(%artist%,FIVE),same)", "same");
    TEXT("$if($longer(%album%,%title%),album)", "album");

    /* Numbers. */
    TEXT("$add(1,2,3) $sub(10,3) $mul(4,5) $div(20,6) $div(5,0)", "6 7 20 3 5");
    TEXT("$mod(10,3) $min(4,2,8) $max(4,2,8)", "1 2 8");
    TEXT("$num(%tracknumber%,3) $num(5,0) $num(-4,3)", "007 5 -04");

    /* Strings. */
    TEXT("$left(%album%,3)|$cut(%album%,3)|$right(%album%,4)", "Inv|Inv|ible");
    TEXT("$substr(%album%,3,5) $len(%album%)", "vin 10");
    TEXT("|$pad(ab,5)|$pad_right(ab,5)|$pad(ab,4,-)|$padcut(abcdef,3)|",
         "|ab   |   ab|ab--|abc|");
    TEXT("$repeat(ab,3) $insert(abc,X,1)", "ababab aXbc");
    /* Case matters: the capital I stays. */
    TEXT("$replace(%album%,i,1,n,N)", "INv1Nc1ble");
    TEXT("|$trim(  a b  )| $lower(%album%) $upper(%album%)",
         "|a b| invincible INVINCIBLE");
    TEXT("$caps(hELLO wORLD) $caps2(hELLO wORLD)", "Hello World HELLO WORLD");
    /* The same where the program's locale is Turkish, in which ctype's
     * toupper('i') is not 'I': fields' names and the case functions are
     * ASCII's. */
    static const char *const turkish[] = {"tr_TR.UTF-8", "tr_TR.utf8",
                                          "tr_CY.UTF-8", "tr_CY.utf8",
                                          "Turkish_Turkey.1254"};
    bool in_turkish = false;
    for (size_t i = 0; !in_turkish && i < sizeof(turkish) / sizeof(*turkish);
         i++)
        in_turkish =
            setlocale(LC_CTYPE, turkish[i]) != NULL && toupper('i') != 'I';
    if (in_turkish) {
        TEXT("%title% $lower(%album%) $upper(%album%)",
             "Mr Z. invincible INVINCIBLE");
        TEXT("$caps(iNVINCIBLE ii)", "Invincible Ii");
        setlocale(LC_CTYPE, "C");
    } else {
        printf("no Turkish locale: that check skipped\n");
    }
    TEXT("$strchr(%album%,i) $strrchr(%album%,i) $strstr(%album%,ble) "
         "$strchr(%album%,z)",
         "4 7 8 0");
    /* UTF-8 counts characters, not bytes. */
    TEXT("$len(Caf\xc3\xa9) $left(Caf\xc3\xa9,4) $right(Caf\xc3\xa9,1)",
         "4 Caf\xc3\xa9 \xc3\xa9");

    /* Tags with several values. */
    TEXT("$meta(genre) $meta(genre,1) $meta_num(genre)", "Pop, Dance Dance 2");
    TEXT("$meta_sep(genre, + ) $meta_sep(genre,/, and )",
         "Pop + Dance Pop and Dance");
    TEXT("$if($meta_test(genre,title),both)", "both");
    TEXT("$if($meta_test(genre,label),both,no)", "no");

    /* Paths: the template's '/' separates; a value's does not. */
    /* Without a format (a rip sets it) or a media: "[CD]". */
    PATH(MADRIP_TEMPLATE_DEFAULT, "Five - Invincible (1999) [CD]/07 - Mr Z");
    madrip_tags_set(tags, "FORMAT", "FLAC", NULL);
    madrip_tags_set(tags, "MEDIA", "Enhanced CD", NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT,
         "Five - Invincible (1999) [Enhanced CD FLAC]/07 - Mr Z");
    /* The first year: the original release's, before this one's. */
    madrip_tags_set(tags, "ORIGINALDATE", "1998-01-16", NULL);
    madrip_tags_set(tags, "LABEL", "Astralwerks", NULL);
    madrip_tags_add(tags, "LABEL", "Source", NULL);
    madrip_tags_set(tags, "CATALOGNUMBER", "CAR 6644-2", NULL);
    madrip_tags_add(tags, "CATALOGNUMBER", "7243 8 44978 2 5", NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT, "Five - Invincible (1998) [Enhanced CD FLAC] "
                                  "{Astralwerks CAR 6644-2}/07 - Mr Z");
    madrip_tags_set(tags, "CATALOGNUMBER", NULL, NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT,
         "Five - Invincible (1998) [Enhanced CD FLAC] {Astralwerks}/07 - Mr Z");
    /* MusicBrainz's "[no label]" is none; a catalog number alone stays. */
    madrip_tags_set(tags, "LABEL", "[no label]", NULL);
    madrip_tags_set(tags, "CATALOGNUMBER", "SELF 1", NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT,
         "Five - Invincible (1998) [Enhanced CD FLAC] {SELF 1}/07 - Mr Z");
    madrip_tags_set(tags, "CATALOGNUMBER", NULL, NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT,
         "Five - Invincible (1998) [Enhanced CD FLAC]/07 - Mr Z");
    madrip_tags_set(tags, "LABEL", NULL, NULL);
    madrip_tags_set(tags, "ORIGINALDATE", NULL, NULL);
    madrip_tags_set(tags, "MEDIA", NULL, NULL);
    madrip_tags_set(tags, "DISCTOTAL", "2", NULL);
    madrip_tags_set(tags, "DISCNUMBER", "2", NULL);
    PATH(MADRIP_TEMPLATE_DEFAULT,
         "Five - Invincible (1999) [CD FLAC]/2-07 - Mr Z");
    madrip_tags_set(tags, "FORMAT", NULL, NULL);
    /* A disc no database knows: its disc ID tells it from another. */
    {
        madrip_tags *known = tags;
        tags = madrip_tags_new(NULL);
        madrip_tags_set(tags, "TRACKNUMBER", "7", NULL);
        madrip_tags_set(tags, "MUSICBRAINZ_DISCID",
                        "KG.NY06lnFMeS7Ks1mw0UPzgJX4-", NULL);
        madrip_tags_set(tags, "FORMAT", "FLAC", NULL);
        PATH(MADRIP_TEMPLATE_DEFAULT,
             "Unknown Artist - Unknown Album "
             "[KG.NY06lnFMeS7Ks1mw0UPzgJX4-] [CD FLAC]/07");
        PATH(MADRIP_TEMPLATE_ALBUM_DEFAULT,
             "Unknown Artist - Unknown Album [KG.NY06lnFMeS7Ks1mw0UPzgJX4-]");
        madrip_tags_free(tags);
        tags = known;
    }
    madrip_tags_set(tags, "TITLE", "AC/DC: \"Back\" <in> Black?", NULL);
    PATH("%artist%/%title%", "Five/AC_DC_ _Back_ _in_ Black_");
    madrip_tags_set(tags, "ALBUM", "..", NULL);
    PATH("%album%/x", "_/x");
    madrip_tags_set(tags, "ALBUM", " spaced. ", NULL);
    PATH("%album%\\x", "spaced/x");
    madrip_tags_set(tags, "ALBUM", "con", NULL);
    PATH("%album%/nul.txt/com1/COM0/lpt9x", "_con/_nul.txt/_com1/COM0/lpt9x");
    PATH("a//b/", "a/b");
    PATH("", "_");
    /* A missing field is '?', which a file system refuses. */
    PATH("%label%", "_");
    /* Long parts are cut, at a character boundary. */
    char long_title[400];
    memset(long_title, 'x', 199);
    strcpy(long_title + 199, "\xc3\xa9yyy");
    madrip_tags_set(tags, "TITLE", long_title, NULL);
    madrip_error err;
    madrip_template *t = NULL;
    char *got = NULL;
    CHECK((t = madrip_template_parse("%title%", &err)));
    CHECK(madrip_template_path(t, tags, &got, &err) == MADRIP_OK);
    CHECK(got && strlen(got) == 199); /* the é would not fit whole */
    madrip_free(got);
    /* No tags at all. */
    CHECK(madrip_template_format(t, NULL, &got, &err) == MADRIP_OK);
    CHECK(got && strcmp(got, "?") == 0);
    madrip_free(got);
    madrip_template_free(t);

    /* Syntax errors, and where. */
    bad("%title", "character 1");
    bad("ab%%", "character 3");
    bad("[%title%", "[ without its ]");
    bad("a]", "without its [");
    bad("$if(%title%,a", "( without its )");
    bad("$", "function");
    bad("$ if(x)", "function");
    bad("'open", "' without its '");
    /* A function that is not one, or with the wrong number of arguments,
     * where foobar2000 would put "[UNKNOWN FUNCTION]" in the name. */
    bad("ab$frobnicate(x)", "character 3: no function is called $frobnicate");
    bad("$nosuchfn()", "no function is called $nosuchfn");
    bad("$if(%title%)", "$if takes 2 to 3 arguments, not 1");
    bad("$left(%title%)", "$left takes 2 arguments, not 1");
    bad("$not()", "$not takes 1 argument, not 0");
    bad("$if3(a)", "$if3 takes 2 to 16 arguments, not 1");
    bad("$replace(a,b,c,d)", "an odd number of arguments, 3 to 16, not 4");
    bad("[$upper(a,b)]", "character 2");
    bad("$if($len(),a)", "character 5: $len takes 1 argument");
    bad("$and(a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p,q)",
        "$and takes 0 to 16 arguments, not 17");
    /* Names have no case; functions with no arguments are fine. */
    TEXT("$UPPER(a)$and()", "A");

    /* Directories. */
    char base[] = "template-dirs";
    char file[128];
    snprintf(file, sizeof(file), "%s/a/b/c.flac", base);
    CHECK(madrip_path_make_parents(file, &err) == MADRIP_OK);
    CHECK(madrip_path_make_parents(file, &err) == MADRIP_OK); /* again */
    FILE *f = fopen(file, "wb");
    CHECK(f != NULL);
    if (f)
        fclose(f);
    remove(file);
    snprintf(file, sizeof(file), "%s/a/b", base);
    remove(file);
    snprintf(file, sizeof(file), "%s/a", base);
    remove(file);
    remove(base);

    madrip_tags_free(tags);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
