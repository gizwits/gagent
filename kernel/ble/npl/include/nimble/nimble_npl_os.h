#ifndef GAGENTS_NIMBLE_NPL_OS_H
#define GAGENTS_NIMBLE_NPL_OS_H

#define BLE_NPL_OS_ALIGNMENT 4
#define BLE_NPL_TIME_FOREVER UINT32_MAX

typedef uint32_t ble_npl_time_t;
typedef int32_t ble_npl_stime_t;

struct ble_npl_eventq;

struct ble_npl_event {
    struct ble_npl_event *next;
    struct ble_npl_eventq *queue;
    ble_npl_event_fn *callback;
    void *arg;
};

struct ble_npl_eventq {
    struct ble_npl_event *head;
    struct ble_npl_event *tail;
    bool eventq; /* The pinned Host tests this for an initialized queue. */
};

struct ble_npl_callout {
    struct ble_npl_callout *next;
    struct ble_npl_event event;
    struct ble_npl_eventq *queue;
    ble_npl_time_t deadline;
    bool active;
};

struct ble_npl_mutex {
    void *owner;
    unsigned depth;
};

struct ble_npl_sem {
    uint16_t tokens;
};

void ble_npl_event_deinit(struct ble_npl_event *event);
void ble_npl_callout_deinit(struct ble_npl_callout *callout);

#endif
