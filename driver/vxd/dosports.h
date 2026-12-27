/* The card's I/O ports for programs in DOS windows. The same file is in the
 * M1 and the M6 driver.
 *
 * COMMAND.COM and most DOS programs set a text mode with INT 10h. In a window
 * the VDD gives them a VGA of their own, but it knows only the ports of a VGA:
 * the card's BIOS also writes the extended registers, through the card's own
 * ports, and with them it would switch the desktop's mode off. So while
 * Windows has the screen the writes of other virtual machines are dropped.
 * They may read: the BIOS waits for bits of some registers.
 *
 * A pair is an index register and its data: reads of the data go to the
 * index which the program wrote, and the card gets its own back.
 *
 * SPDX-License-Identifier: MIT */

/* before it: REGS, PORTPAIR and pairs[] (no_write: bits of the index's first
 * byte that open the data for writing), which ends with data_len 0 */

static DWORD sys_vm;
static BOOL mode_changing;          /* the VDD is about to give or take the screen */
static DWORD block_io;              /* the 256 ports of the card, 0: none */
static BYTE dos_index[256];

#define IO_WORD   0x08
#define IO_DWORD  0x10
#define IO_OUTPUT 0x04

static void port_out(DWORD port, DWORD type, DWORD v)
{
    if (type & IO_DWORD)
        outpd((WORD)port, v);
    else if (type & IO_WORD)
        outpw((WORD)port, (WORD)v);
    else
        outp((WORD)port, (BYTE)v);
}

static DWORD port_in(DWORD port, DWORD type, DWORD eax)
{
    if (type & IO_DWORD)
        return inpd((WORD)port);
    if (type & IO_WORD)
        return (eax & 0xFFFF0000ul) | inpw((WORD)port);
    return (eax & 0xFFFFFF00ul) | inp((WORD)port);
}

/* a mode set for the screen, or Windows does not have it: the VM may write */
static BOOL may_write(DWORD vm)
{
    DWORD owner = 0;
    if (vm == sys_vm || mode_changing)
        return TRUE;
    _asm {
        push ebx
        push esi
        push edi
        mov ebx, vm
    }
    VxDCall(VDD, Get_VM_Info);      /* EDI: the VM that has the CRTC */
    _asm {
        mov owner, edi
        pop edi
        pop esi
        pop ebx
    }
    return owner != sys_vm;
}

DWORD irq_off(void);
#pragma aux irq_off = "pushfd" "pop eax" "cli" value [eax];
void irq_back(DWORD flags);
#pragma aux irq_back = "push eax" "popfd" parm [eax];

static DWORD read_pair(const PORTPAIR *p, DWORD port, DWORD type, DWORD eax)
{
    BYTE old[4];
    DWORD i, at = block_io + p->index, flags = irq_off();
    for (i = 0; i < p->index_len; i++) {
        old[i] = inp((WORD)(at + i));
        outp((WORD)(at + i), i ? dos_index[p->index + i] : dos_index[p->index] & ~p->no_write);
    }
    eax = port_in(port, type, eax);
    for (i = 0; i < p->index_len; i++)
        outp((WORD)(at + i), old[i]);
    irq_back(flags);
    return eax;
}

/* one access: EBX the VM, ECX the type, EDX the port, EAX the data */
void __stdcall dos_port(REGS *r)
{
    DWORD i, n = r->ecx & IO_DWORD ? 4 : r->ecx & IO_WORD ? 2 : 1, at = r->edx - block_io;
    BOOL ours = block_io && at < 256, out = (r->ecx & IO_OUTPUT) != 0;
    const PORTPAIR *p;

    if (out) {
        if (may_write(r->ebx))
            port_out(r->edx, r->ecx, r->eax);
        else if (ours)
            for (i = 0; i < n && at + i < 256; i++)
                dos_index[at + i] = (BYTE)(r->eax >> (8 * i));
        return;
    }
    if (ours && !may_write(r->ebx))
        for (p = pairs; p->data_len; p++)
            if (at >= p->data && at < (DWORD)p->data + p->data_len) {
                r->eax = read_pair(p, r->edx, r->ecx, r->eax);
                return;
            }
    r->eax = port_in(r->edx, r->ecx, r->eax);
}

void __declspec(naked) dos_port_entry(void)
{
    _asm {
        test ecx, 20h               /* INS, OUTS: VMM cuts them into single ones */
        jnz string
        pushad
        push esp
        call dos_port
        popad
        ret
    string:
    }
    VMMJmp(Simulate_IO);
}

static void trap_port(DWORD port)
{
    DWORD vm = sys_vm;
    BOOL taken = FALSE;
    _asm {
        push ebx
        push esi
        mov esi, offset dos_port_entry
        mov edx, port
    }
    VMMCall(Install_IO_Handler);
    _asm {
        jnc done
        mov taken, 1
    done:
        pop esi
        pop ebx
    }
    if (taken)
        return;
    _asm {
        push ebx
        mov ebx, vm
        mov edx, port
    }
    VMMCall(Disable_Local_Trapping);    /* Windows itself: straight to the card */
    _asm pop ebx
}

static void trap_block(DWORD bar)
{
    DWORD i;
    if (!(bar & 1) || (bar & 0xFF00) == 0 || bar >> 16)
        return;
    block_io = bar & 0xFF00;
    for (i = 0; i < 256; i++)
        trap_port(block_io + i);
}

static void get_sys_vm(void)
{
    DWORD vm = 0;
    _asm push ebx
    VMMCall(Get_Sys_VM_Handle);
    _asm {
        mov vm, ebx
        pop ebx
    }
    sys_vm = vm;
}

/* mini-VDD functions between which the VDD sets the mode of the new owner */
DWORD __stdcall mode_change_on(REGS *r) { (void)r; mode_changing = TRUE; return 0; }
DWORD __stdcall mode_change_off(REGS *r) { (void)r; mode_changing = FALSE; return 0; }
