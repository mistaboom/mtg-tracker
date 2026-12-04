#pragma once
#include "counter_transfer.h"

// Little-endian integers, counted printable ASCII names, no native padding.
// The outer group envelope supplies the group ID and transport source.
typedef enum {
    TX_OFFER = 1, TX_CHECK, TX_LIVE, TX_CLAIM, TX_GRANT, TX_REJECT,
    TX_WITHDRAW, TX_ACK, TX_FINISH
} transfer_packet_kind_t;

typedef struct {
    transfer_packet_kind_t kind;
    transfer_key_t key;
    uint8_t count, index;
    counter_item_t item;
} transfer_packet_t;

size_t transfer_pack(uint8_t out[GROUP_MESSAGE_MAX], const transfer_packet_t *packet);
bool transfer_unpack(transfer_packet_t *packet, const uint8_t *data, size_t len);
size_t transfer_encode(uint8_t out[TRANSFER_STORE_MAX], const transfer_saved_t *saved);
bool transfer_decode(transfer_saved_t *saved, const uint8_t *data, size_t len);
