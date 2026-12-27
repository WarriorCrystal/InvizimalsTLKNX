/* {first, end}. From VM_TOUCH_LOG runs of both games on the PC, rounded out
 * to whole regions: a level not visited may touch its neighbours. */
{ 0x00000000u, 0x11000000u },   /* main memory, TLS */
{ 0x20000000u, 0x21000000u },   /* HLE injected data */
{ 0x3B000000u, 0x3C000000u },
{ 0x40000000u, 0x41000000u },
{ 0xC0000000u, 0xD0200000u },   /* video memory; first stacks */
{ 0xDF000000u, 0xDF800000u },
{ 0xEC000000u, 0xED000000u },   /* off_rt_get reads a target there */
