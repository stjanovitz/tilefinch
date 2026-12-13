#include "tilefinch/psp_input_page_media.h"

const char *psp_input_page_media_target_name(TilefinchMediaFocusTarget target)
{
    switch (target) {
    case TILEFINCH_PAGE_MEDIA_CARD: return "card";
    case TILEFINCH_PAGE_MEDIA_AUTHOR: return "author";
    case TILEFINCH_PAGE_MEDIA_AUTHOR_PLAYER: return "author-player";
    case TILEFINCH_PAGE_MEDIA_ELEMENT: return "element";
    case TILEFINCH_PAGE_MEDIA_ELEMENT_PLAYER: return "element-player";
    case TILEFINCH_PAGE_MEDIA_NONE:
    default: return "none";
    }
}
