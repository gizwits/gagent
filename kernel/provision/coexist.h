#ifndef GAGENTS_PROVISION_COEXIST_H
#define GAGENTS_PROVISION_COEXIST_H

// Call once for BLE provisioning, before registering either radio's OSI table.
int provision_coexist_prepare(void);

int coex_init(void);
int coex_enable(void);

#endif
