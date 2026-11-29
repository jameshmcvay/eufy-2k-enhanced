"""Checked patches for bounded ONVIF transition delivery, against pinned source."""
from pathlib import Path
import shutil
from common import HERE,require

def patch_events(source):
    def change(name,old,new,count=1):
        p=source/name;s=p.read_text();require(s.count(old)==count,'ONVIF event patch mismatch: '+name+' '+old[:60]);p.write_text(s.replace(old,new))
    shutil.copyfile(HERE/'assets/onvif_queue.h',source/'eufy_onvif_queue.h')
    change('utils.h','typedef struct {\n    int id;', '#include "eufy_onvif_queue.h"\ntypedef struct {\n    struct eufy_queue queue;\n    int id;')
    change('events_service.c','            subs_evts->subscriptions[i].id = subscription_id;', '            eufy_queue_reset(&subs_evts->subscriptions[i].queue);\n            subs_evts->subscriptions[i].id = subscription_id;',2)
    # Keep subscription allocation and its initial snapshot under one lock.
    change('events_service.c','    sem_memory_post();\n    sub_index = i;\n    if (sub_index == MAX_SUBSCRIPTIONS) {', '    sub_index = i;\n    if (sub_index == MAX_SUBSCRIPTIONS) {\n        sem_memory_post();',2)
    change('events_service.c','    // Force notification with Property "Initialized"\n    sem_memory_wait();', '    // Allocation and initial snapshot share the lock.',2)
    change('events_service.c','            subs_evts->events[i].pull_send_initialized |= (1 << sub_index);\n            subs_evts->events[i].pull_notify |= (1 << sub_index);', '''            eufy_queue_add(&subs_evts->subscriptions[sub_index].queue, i,
                subs_evts->events[i].is_on, 1, time(NULL));''',2)
    change('events_service.c','if ((sub_id <= 0) || (sub_id > MAX_SUBSCRIPTIONS))', 'if ((sub_id <= 0) || (sub_id > 65535))',1)
    change('events_service.c','    int timeout_sec = interval2sec(timeout);', '''    if (*endptr || limit < 1) { send_action_failed_fault("events_service", -5); return -5; }
    int timeout_sec = interval2sec(timeout);
    if (timeout_sec < 0) { send_action_failed_fault("events_service", -5); return -5; }''')
    change('events_service.c','    if (limit > MAX_EVENTS)\n        limit = MAX_EVENTS;', '    if (limit > EUFY_EVENT_CAPACITY)\n        limit = EUFY_EVENT_CAPACITY;')
    change('events_service.c','"%d", MAX_EVENTS);','"%d", EUFY_EVENT_CAPACITY);')
    change('events_service.c','if (subs_evts->events[i].pull_notify & (1 << sub_index)) {', 'if (subs_evts->subscriptions[sub_index].queue.count || subs_evts->subscriptions[sub_index].queue.lost) {')
    p=source/'events_service.c';s=p.read_text()
    start=s.index('    // We need 1st step to evaluate content length',s.index('int events_pull_messages()'))
    end=s.index('\nint events_subscribe()',start)
    s=s[:start]+'''    /* Copy and consume a stable batch under lock; never hold it on socket IO.
     * A transport failure can lose a response: clients must mark that interval
     * unknown and start a new subscription. No replay/ack protocol is claimed. */
    sem_memory_wait();
    struct eufy_queue *q = &subs_evts->subscriptions[sub_index].queue;
    if (q->lost || subs_evts->subscriptions[sub_index].id != sub_id ||
            subs_evts->subscriptions[sub_index].used != SUB_PULL) {
        int lost = q->lost;
        sem_memory_post(); destroy_shared_memory((void *)subs_evts, 0);
        send_fault("events_service", "Receiver", "ter:ActionFailed", "ter:ActionFailed",
            lost ? "EventBufferOverflow: motion history lost; create a new subscription" : "Subscription unavailable", "");
        return -10;
    }
    unsigned batch = q->count < (unsigned)limit ? q->count : (unsigned)limit;
    struct eufy_event batch_events[EUFY_EVENT_CAPACITY];
    for(unsigned n=0; n<batch; n++)batch_events[n]=q->items[(q->head+n)%EUFY_EVENT_CAPACITY];
    eufy_queue_drop(q,batch);
    sem_memory_post(); destroy_shared_memory((void *)subs_evts,0);
    total_size = 0;
    for (c=0; c<2; c++) {
        dest = c ? dest_a : NULL;
        if(c) output_http_headers(total_size);
        size = cat(dest, "events_service_files/PullMessages_1.xml", 4,
            "%CURRENT_TIME%", iso_str, "%TERMINATION_TIME%", iso_str_2);
        if(!c)total_size += size;
        for(unsigned n=0; n<batch; n++) {
            struct eufy_event *e=&batch_events[n];
            i=e->event; to_iso_date(iso_str_3, sizeof(iso_str_3), (time_t)e->utc);
            size=cat(dest, "events_service_files/PullMessages_2.xml", 14,
                "%TOPIC%", service_ctx.events[i].topic,
                "%UTC_TIME%", iso_str_3,
                "%PROPERTY%", e->initialized ? "Initialized" : "Changed",
                "%SOURCE_NAME%", service_ctx.events[i].source_name,
                "%SOURCE_VALUE%", service_ctx.events[i].source_value,
                "%DATA_NAME%", "State", "%DATA_VALUE%", e->state ? "true" : "false");
            if(!c)total_size += size;
        }
        size=cat(dest,"events_service_files/PullMessages_3.xml",0);
        if(!c)total_size += size;
    }
    return total_size;
}
''' + s[end:];p.write_text(s)
    # Queue every observed transition, independently for each live subscriber.
    change('onvif_notify_server.c','subs_evts->events[i].pull_notify |= (1 << j);', '''eufy_queue_add(&subs_evts->subscriptions[j].queue, i,
                                        subs_evts->events[i].is_on, 0, now);''',3)
    # A dropped inotify event must never masquerade as quiet motion.
    change('onvif_notify_server.c','            event = (const struct inotify_event *) ptr;', '''            event = (const struct inotify_event *) ptr;
            if(event->mask & (IN_Q_OVERFLOW|IN_IGNORED|IN_DELETE_SELF|IN_MOVE_SELF)) exit(EXIT_FAILURE);''')
    change('onvif_notify_server.c','            return -1;\n        }\n\n        /* If the nonblocking', '            exit(EXIT_FAILURE);\n        }\n\n        /* If the nonblocking')
    change('onvif_notify_server.c','            log_error("inotify interface not implemented, try poll strategy");','            exit(EXIT_FAILURE); /* Poll fallback can coalesce transitions. */')
    change('onvif_notify_server.c','IN_CREATE | IN_DELETE);','IN_CREATE | IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF);')
    change('onvif_notify_server.c','            if (poll_num > 0) {','            if (poll_num > 0) {\n                if(fds[0].revents & (POLLERR|POLLHUP|POLLNVAL)) exit(EXIT_FAILURE);')

    # Readiness handshake: watcher installed -> first source sample -> observed
    # source-ready event. HTTP cannot expose an invented initial false state.
    change('onvif_notify_server.c','    // Create thread to monitor subscriptions->push_need_sync','''    char ready[1024]; snprintf(ready,sizeof(ready),"%s/notify-ready",INOTIFY_DIR);
    FILE *ready_file=fopen(ready,"wx"); if(!ready_file) exit(EXIT_FAILURE); fclose(ready_file);
    // Create thread to monitor subscriptions->push_need_sync''')
    change('onvif_notify_server.c','            /* Print event type. */','''            if ((event->mask & IN_CREATE) && event->len && !strcmp(event->name,"source-ready")) {
                char ready[1024]; snprintf(ready,sizeof(ready),"%s/events-ready",dir);
                FILE *f=fopen(ready,"wx"); if(!f) exit(EXIT_FAILURE); fclose(f);
            }
            /* Print event type. */''')
