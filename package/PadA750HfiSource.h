#define PAD_HFI_TABLE_DWORDS 210u
#define PAD_HFI_RING_DWORD_OFFSET 212u
#define PAD_HFI_QUEUE_TYPE(queue) \
    (((queue) == 2 ? 40u : 10u) << 8 | (queue))
