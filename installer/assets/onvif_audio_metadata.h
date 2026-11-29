/* Only our AAC-LC profiles: 16 kHz/32 kbps or 48 kHz/128 kbps.
 * Applied on both the content-length and output passes through the XML template.
 */
static int eufy_audio_replace(char *line, size_t cap, const char *token, const char *value) {
    char *p;
    size_t token_len=strlen(token), value_len=strlen(value);
    while ((p=strstr(line,token)) != NULL) {
        size_t len=strlen(line), tail=strlen(p+token_len);
        if (len-token_len+value_len >= cap) return -1;
        memmove(p+value_len,p+token_len,tail+1);
        memcpy(p,value,value_len);
    }
    return 0;
}
static int eufy_audio_template(char *line, size_t cap, int audio48) {
    return eufy_audio_replace(line,cap,"%EUFY_AUDIO_RATE%",audio48?"48":"16") ||
           eufy_audio_replace(line,cap,"%EUFY_AUDIO_BITRATE%",audio48?"128":"32");
}
