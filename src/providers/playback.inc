const char *provider_play_entry(
    const BrowserEngine *engine, lxb_dom_node_t *node)
{
    /* Only the watch hero inherits a history entry's time. Chapters and
       other media links use their own authored destinations. */
    static const lxb_char_t marker[] = "data-tilefinch-youtube-watch-play";
    return site_host_page(engine)->page.runtime == NULL
        && browser_engine_attribute_owner(node, marker, sizeof(marker) - 1u) != NULL
        ? navigation_active_document_url(site_host_page(engine)) : NULL;
}
