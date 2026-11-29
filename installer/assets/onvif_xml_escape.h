#ifndef EUFY_ONVIF_XML_ESCAPE_H
#define EUFY_ONVIF_XML_ESCAPE_H
#include <stddef.h>
#include <string.h>
static const char *eufy_xml_entity(unsigned char c) {
    switch(c) {
    case '&': return "&amp;";
    case '<': return "&lt;";
    case '>': return "&gt;";
    case '"': return "&quot;";
    case '\'': return "&#39;";
    default: return NULL;
    }
}
/* In-place expansion, no allocation. Validate the whole result before writing,
 * including its terminator; insufficient or unterminated input stays intact. */
static int eufy_xml_escape(char *text, size_t capacity) {
    if(!text || !capacity) return -1;
    size_t length=0, needed=0;
    while(length<capacity && text[length]) {
        const char *entity=eufy_xml_entity((unsigned char)text[length]);
        size_t n=entity?strlen(entity):1;
        if(n>capacity-1-needed) return -1;
        needed+=n; length++;
    }
    if(length==capacity) return -1;
    text[needed]=0;
    while(length) {
        unsigned char c=(unsigned char)text[--length];
        const char *entity=eufy_xml_entity(c);
        if(entity) {
            size_t n=strlen(entity); needed-=n;
            memcpy(text+needed,entity,n);
        } else text[--needed]=(char)c;
    }
    return 0;
}
#endif
