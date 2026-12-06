/* switch.S - context switch + interrupt entry stubs */
.section .text

/* void context_switch(uint32_t *old_esp, uint32_t new_esp) */
.global context_switch
context_switch:
    mov  4(%esp), %eax          /* eax = &old->esp */
    mov  8(%esp), %edx          /* edx = new esp   */
    pushf
    push %ebp
    push %ebx
    push %esi
    push %edi
    mov  %esp, (%eax)           /* save old context */
    mov  %edx, %esp             /* switch stacks    */
    pop  %edi
    pop  %esi
    pop  %ebx
    pop  %ebp
    popf
    ret

/* IRQ0 (PIT timer) */
.extern timer_irq_handler
.global irq0_stub
irq0_stub:
    pusha
    cld
    call timer_irq_handler
    popa
    iret

/* CPU exceptions 0..31: push the vector number and call C */
.extern exception_handler
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
exc_stub\n:
    cli
    cld
    push $\n
    call exception_handler
1:  hlt
    jmp 1b
.endr

.section .rodata
.align 4
.global exc_table
exc_table:
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .long exc_stub\n
.endr

.section .note.GNU-stack,"",@progbits
