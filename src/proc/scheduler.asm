extern sched_stack_top

%macro switch_to_core_stack 0      ; leaves the core id in edi
    swapgs
    mov  ecx, dword [gs:0x18]
    swapgs
    mov  edi, ecx
    lea  rdx, [rel sched_stack_top]
    mov  rsp, [rdx + rcx*8]
%endmacro

global cpu_scheduler_task
extern cpu_scheduler_task_c
cpu_scheduler_task:
    cli
    switch_to_core_stack
    call cpu_scheduler_task_c

.hang:
    hlt
    jmp .hang


global kcontext_block
global kcontext_resume

; void kcontext_block(uint64_t *saved_rsp, mutex *m)
kcontext_block:
    cli
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov  [rdi], rsp             ; where to restart from
    mov  r12, rsi               ; the mutex (r12 was just saved)

    switch_to_core_stack

    mov  byte [r12], 0          ; unlock m (atomic_flag clear); from here another core may resume the thread
    call cpu_scheduler_task_c

; void kcontext_resume(uint64_t saved_rsp)
kcontext_resume:
    cli
    mov  rsp, rdi
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rbx
    pop  rbp
    ret                         ; returns into block(), right after kcontext_block

global user_task_hook
user_task_hook:
    pop rdx
    pop rsi
    pop rdi
    iretq