#include "tilefinch/omnibox.h"
#include "tilefinch/site_adapter.h"

#include <stdio.h>
#include <string.h>

#define CHECK(value) do { \
    if (!(value)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #value); \
        return 1; \
    } \
} while (0)

static bool resolves(
    const char *input, BrowserSearchEngine engine, const char *expected)
{
    char output[512];
    return browser_omnibox_resolve(
               input, engine, output, sizeof(output))
        && strcmp(output, expected) == 0;
}

static bool resolves_kind(
    const char *input, BrowserSearchEngine engine, const char *expected,
    BrowserOmniboxResolutionKind expected_kind)
{
    char output[512];
    BrowserOmniboxResolutionKind kind = BROWSER_OMNIBOX_NAVIGATION;
    return browser_omnibox_resolve_kind(
               input, engine, output, sizeof(output), &kind)
        && strcmp(output, expected) == 0 && kind == expected_kind;
}

int main(void)
{
    char web[128];
    CHECK(browser_omnibox_resolve_web("intranet:8443/path ", true, BROWSER_SEARCH_GOOGLE,
        NULL, web, sizeof(web)) && !strcmp(web, "https://intranet:8443/path"));
    CHECK(browser_omnibox_resolve_web("intranet", false, BROWSER_SEARCH_GOOGLE,
        NULL, web, sizeof(web)) && !strcmp(web, "https://intranet/"));
    CHECK(browser_omnibox_resolve_web("two words", true, BROWSER_SEARCH_CUSTOM,
        "https://example.test/?q=", web, sizeof(web)) && !strcmp(web, "https://example.test/?q=two%20words"));
    CHECK(!browser_omnibox_resolve_web("two words", false, BROWSER_SEARCH_GOOGLE,
        NULL, web, sizeof(web)) && !*web);
    CHECK(!browser_omnibox_resolve_web("ftp://example.test", true, BROWSER_SEARCH_GOOGLE,
        NULL, web, sizeof(web)) && !*web);
    CHECK(!browser_omnibox_resolve_web("https://bad host", true, BROWSER_SEARCH_GOOGLE,
        NULL, web, sizeof(web)) && !*web);
    CHECK(resolves_kind(" //Example.Test/path ", BROWSER_SEARCH_GOOGLE,
        "https://example.test/path", BROWSER_OMNIBOX_NAVIGATION));
    CHECK(resolves(
        " https://example.test/a?q=one ", BROWSER_SEARCH_GOOGLE,
        "https://example.test/a?q=one"));
    CHECK(resolves(
        "en.wikipedia.org/wiki/PSP", BROWSER_SEARCH_GOOGLE,
        "https://en.wikipedia.org/wiki/PSP"));
    CHECK(resolves(
        "localhost:8080/test", BROWSER_SEARCH_GOOGLE,
        "https://localhost:8080/test"));
    CHECK(resolves_kind(
        "[2001:db8::1]:8080/test", BROWSER_SEARCH_GOOGLE,
        "https://[2001:db8::1]:8080/test",
        BROWSER_OMNIBOX_NAVIGATION));
    CHECK(resolves_kind(
        "127.0.0.1:8080/test", BROWSER_SEARCH_GOOGLE,
        "https://127.0.0.1:8080/test",
        BROWSER_OMNIBOX_NAVIGATION));
    CHECK(resolves_kind(
        "xn--bcher-kva.example/a", BROWSER_SEARCH_GOOGLE,
        "https://xn--bcher-kva.example/a",
        BROWSER_OMNIBOX_NAVIGATION));
    CHECK(resolves_kind(
        "HTTPS://Example.Test:443/a/../b", BROWSER_SEARCH_GOOGLE,
        "https://example.test/b",
        BROWSER_OMNIBOX_NAVIGATION));
    CHECK(resolves(
        "portable web browser", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=portable%20web%20browser"));
    CHECK(resolves(
        "portable & fast", BROWSER_SEARCH_BING,
        "https://www.bing.com/search?q=portable%20%26%20fast"));
    CHECK(resolves(
        "PSP homebrew", BROWSER_SEARCH_DUCKDUCKGO,
        "https://lite.duckduckgo.com/lite/?q=PSP%20homebrew"));
    CHECK(resolves_kind(
        "http://bad host/path", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=http%3A%2F%2Fbad%20host%2Fpath",
        BROWSER_OMNIBOX_SEARCH));
    CHECK(resolves_kind(
        "ftp://example.test/file", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=ftp%3A%2F%2Fexample.test%2Ffile",
        BROWSER_OMNIBOX_SEARCH));
    CHECK(resolves_kind(
        "example.test.:443", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=example.test.%3A443",
        BROWSER_OMNIBOX_SEARCH));
    CHECK(resolves_kind(
        "example.test:99999", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=example.test%3A99999",
        BROWSER_OMNIBOX_SEARCH));
    CHECK(resolves_kind(
        "bücher.example", BROWSER_SEARCH_GOOGLE,
        "https://www.google.com/search?q=b%C3%BCcher.example",
        BROWSER_OMNIBOX_SEARCH));
    CHECK(strcmp(
        browser_search_engine_name(BROWSER_SEARCH_DUCKDUCKGO),
        "DUCKDUCKGO LITE") == 0);

    char tiny[8] = "dirty";
    CHECK(!browser_omnibox_resolve(
        "this will not fit", BROWSER_SEARCH_GOOGLE, tiny, sizeof(tiny)));
    CHECK(tiny[0] == '\0');
    char empty[8] = "dirty";
    CHECK(!browser_omnibox_resolve(
        "   ", BROWSER_SEARCH_GOOGLE, empty, sizeof(empty)));
    CHECK(empty[0] == '\0');
    char url[256];
    CHECK(browser_omnibox_resolve_entry("  rock & café  ", QUICK_SEARCH_PROVIDER,
          BROWSER_SEARCH_GOOGLE, NULL, url, sizeof(url))
          && !strcmp(url, "https://m.youtube.com/results?search_query=rock%20%26%20caf%C3%A9")
          && site_adapter_handles_navigation("GET", url));
    CHECK(browser_omnibox_resolve_entry("a.test", QUICK_SEARCH_WIKIPEDIA,
          BROWSER_SEARCH_BING, NULL, url, sizeof(url))
          && !strcmp(url, "https://en.wikipedia.org/w/index.php?search=a.test"));
    for (unsigned i = 0; i < 3; i++) {
        char expected[256];
        CHECK(browser_omnibox_resolve("test query", i, expected, sizeof(expected)));
        CHECK(browser_omnibox_resolve_entry("test query", QUICK_SEARCH_DEFAULT, i, NULL, url, sizeof(url))
              && !strcmp(url, expected));
        CHECK(browser_omnibox_resolve_entry("test query", QUICK_SEARCH_GOOGLE + i,
              (i + 1) % 3, NULL, url, sizeof(url)) && !strcmp(url, expected));
    }
    CHECK(!browser_omnibox_resolve_entry(" ", QUICK_SEARCH_DEFAULT, 0, NULL, url, sizeof(url)) && !*url);
    CHECK(!browser_omnibox_resolve_entry("test", QUICK_SEARCH_COUNT, 0, NULL, url, sizeof(url)) && !*url);
    CHECK(!browser_omnibox_resolve_entry("test", QUICK_SEARCH_PROVIDER, 0, NULL, tiny, sizeof(tiny)) && !*tiny);
    const char *tpl = "https://search.test/find?src=A%20B&query=%s&lang=en";
    CHECK(browser_omnibox_resolve_entry("  C++ & café  ", QUICK_SEARCH_OFF,
        BROWSER_SEARCH_CUSTOM, tpl, url, sizeof(url))
        && !strcmp(url, "https://search.test/find?src=A%20B&query=C%2B%2B%20%26%20caf%C3%A9&lang=en"));
    CHECK(browser_omnibox_resolve_entry("example.org", QUICK_SEARCH_DEFAULT,
        BROWSER_SEARCH_CUSTOM, "https://search.test/?q=", url, sizeof(url))
        && !strcmp(url, "https://search.test/?q=example.org"));
    CHECK(browser_omnibox_resolve_entry("example.org", QUICK_SEARCH_OFF,
        BROWSER_SEARCH_CUSTOM, tpl, url, sizeof(url))
        && !strcmp(url, "https://example.org/"));
    CHECK(browser_omnibox_resolve_entry("one/two", QUICK_SEARCH_DEFAULT,
        BROWSER_SEARCH_CUSTOM, "https://search.test/%s?lang=en", url, sizeof(url))
        && !strcmp(url, "https://search.test/one%2Ftwo?lang=en"));
    CHECK(browser_omnibox_resolve_entry("video", QUICK_SEARCH_PROVIDER,
        BROWSER_SEARCH_CUSTOM, tpl, url, sizeof(url)) && site_adapter_handles_navigation("GET", url));
    CHECK(!browser_omnibox_resolve_entry("two words", QUICK_SEARCH_OFF,
        BROWSER_SEARCH_CUSTOM, NULL, url, sizeof(url)) && !*url);
    CHECK(!browser_omnibox_resolve_entry("test", QUICK_SEARCH_DEFAULT,
        BROWSER_SEARCH_CUSTOM, tpl, url, strlen(tpl) + 2u) && !*url);
    const char *bad[] = {"", "https://search.test/", "http://search.test/?q=%s",
        "https://%s.test/", "https://search.test/?q=%s&x=%s", "https://search.test/#%s",
        "https://search.test/%s%", "https://search.test/%s?q=%2", "https://search.test/?q=%s\n",
        "https://you@search.test/?q=%s", "https://search.test/a=", "file:///search?q=%s"};
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); i++)
        CHECK(!browser_search_url_valid(bad[i]));
    char limit[BROWSER_SEARCH_URL_MAX + 2u];
    snprintf(limit, sizeof(limit), "https://search.test/?q=%%s&tag=");
    size_t start = strlen(limit);
    memset(limit + start, 'a', sizeof(limit) - start - 1u);
    limit[sizeof(limit)-1u] = '\0';
    CHECK(!browser_search_url_valid(limit));
    limit[BROWSER_SEARCH_URL_MAX] = '\0';
    CHECK(browser_search_url_valid(limit));
    puts("omnibox-tests: ok");
    return 0;
}
