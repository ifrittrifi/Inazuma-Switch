// Letak variabel penjadwal OS game ini (wiinx-scan os-globals pada SelectThread 0x80290950).
#include "guest_os_layout.h"

namespace {
RuntimeGuestOs::Layout GuestOsLayout() {
    RuntimeGuestOs::Layout layout;
    layout.run_queue = 0x808988B0u;
    layout.run_queue_bits = 0x8050DC50u;
    layout.reschedule = 0x8050DC4Cu;
    layout.scheduler_disable_count = 0x8050DC48u;
    layout.default_thread = 0x80898598u;
    layout.idle_thread = 0x808989B0u;
    layout.interrupt_handler_table_ptr = 0x8050DC20u;
    layout.alarm_queue_r13_offset = 0x00006830u;
    layout.load_context = 0x80289B60u;
    return layout;
}
struct Install { Install() { RuntimeGuestOs::install(GuestOsLayout()); } };
const Install g_install;
}  // namespace
