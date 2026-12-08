zuzu_add_program(speedtest
  LIBS zuzu::fs
  SOURCES
    bench_ipc.c
    bench_kernel.c
    bench_mem.c
    bench_misc.c
    bench_sched.c
    main.c
    out.c
    stats.c)
