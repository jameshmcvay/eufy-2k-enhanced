"""Bind ONVIF requests to a subscription generation, including in-flight pulls."""
import shutil
from common import HERE, require

def patch_subscription(source):
    def change(name, old, new, count=1):
        p = source / name
        s = p.read_text()
        require(s.count(old) == count, 'ONVIF subscription patch mismatch: ' + name + ' ' + old[:60])
        p.write_text(s.replace(old, new))

    shutil.copyfile(HERE/'assets/onvif_subscription.h', source/'eufy_onvif_subscription.h')
    change('utils.h', '    int id;\n', '    int id;\n    char generation[33];\n')
    change('events_service.c', '#include "events_service.h"', '#include "events_service.h"\n#include "eufy_onvif_subscription.h"')
    # Generate before taking the shared-memory lock; failure never allocates a
    # half-initialized subscription. Keep a local copy for the returned URL.
    change('events_service.c', '    char my_port[8];', '''    char my_port[8];
    char generation[33];
    if (eufy_subscription_token(generation)) {
        send_action_failed_fault("events_service", -11); return -11;
    }''', 2)
    change('events_service.c', '            subs_evts->subscriptions[i].id = subscription_id;', '''            subs_evts->subscriptions[i].id = subscription_id;
            memcpy(subs_evts->subscriptions[i].generation, generation, sizeof(generation));''', 2)
    change('events_service.c', '"http://%s%s/onvif/events_service?sub=%d", service_ctx.address_url, my_port, subscription_id);',
           '"http://%s%s/onvif/events_service?sub=%d-%s", service_ctx.address_url, my_port, subscription_id, generation);', 2)
    change('events_service.c', '    char *sub_id_s;\n    int sub_id, sub_index;',
           '    char generation[33];\n    int sub_id, sub_index;', 4)
    old = '''    sub_id_s = (char *) malloc((qs_size + 1) * sizeof(char));
    memset(sub_id_s, '\\0', qs_size + 1);
    strncpy(sub_id_s, qs_string, qs_size);
    sub_id = atoi(sub_id_s);
    free(sub_id_s);
    if ((sub_id <= 0) || (sub_id > 65535)) {'''
    change('events_service.c', old,
           '    if (eufy_subscription_parse(qs_string, (size_t)qs_size, &sub_id, generation)) {', 4)
    change('events_service.c', 'if (subs_evts->subscriptions[i].id == sub_id) {', '''if (subs_evts->subscriptions[i].id == sub_id &&
                subs_evts->subscriptions[i].used != SUB_UNUSED &&
                !strcmp(subs_evts->subscriptions[i].generation, generation)) {''', 4)

    # An old long poll can outlive Unsubscribe and allocation of its slot.
    # Check under the lock before both expiry mutation and queue consumption.
    guard = '''    if (subs_evts->subscriptions[sub_index].id != sub_id ||
            subs_evts->subscriptions[sub_index].used != SUB_PULL ||
            strcmp(subs_evts->subscriptions[sub_index].generation, generation)) {
        sem_memory_post(); destroy_shared_memory((void *)subs_evts, 0);
        send_fault("events_service", "Receiver", "wsrf-rw:ResourceUnknownFault",
            "wsrf-rw:ResourceUnknownFault", "Subscription unavailable", "");
        return -10;
    }
'''
    change('events_service.c', '            if (subs_evts->subscriptions[sub_index].queue.count ||',
           guard + '            if (subs_evts->subscriptions[sub_index].queue.count ||')
    change('events_service.c', '    if (previous_expire_time > now + timeout_sec) {',
           guard + '    if (previous_expire_time > now + timeout_sec) {')
    change('events_service.c', '    if (q->lost || subs_evts->subscriptions[sub_index].id != sub_id ||',
           '    if (q->lost || strcmp(subs_evts->subscriptions[sub_index].generation, generation) ||\n            subs_evts->subscriptions[sub_index].id != sub_id ||')
