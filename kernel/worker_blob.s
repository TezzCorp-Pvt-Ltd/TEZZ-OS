.section .rodata
.global worker_start,worker_end
worker_start:
.incbin "worker.bin"
worker_end:
