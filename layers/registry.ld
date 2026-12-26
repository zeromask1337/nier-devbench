/* Private zero-filled storage for a Linux pthread mutex and two list heads.
   Blood owns the registry and releases each node at Vulkan destruction. */
SECTIONS {
  .bss.devbench (NOLOAD) : ALIGN(64) {
    HIDDEN(db_registry = .);
    . += 128;
  }
}
INSERT AFTER .bss;
