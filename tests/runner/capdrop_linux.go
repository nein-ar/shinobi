package main

import (
	"syscall"
	"unsafe"
)

// the cases are run as the user, with no capability of its own: a file the
// case makes unreadable must stay unreadable here, as it is for a user, and a
// root or DAC override on the sandbox would hide it. the sets are cleared
// before any case starts, so every child of the runner inherits none.
type capheader struct {
	version uint32
	pid     int32
}

type capdata struct {
	effective   uint32
	permitted   uint32
	inheritable uint32
}

// linux capability version 3 takes two data words, one per 32 capabilities.
const capabilityversion3 = 0x20080522

func dropcapabilities() error {
	hdr := capheader{version: capabilityversion3}
	var data [2]capdata
	_, _, errno := syscall.RawSyscall(syscall.SYS_CAPSET, uintptr(unsafe.Pointer(&hdr)), uintptr(unsafe.Pointer(&data[0])), 0)
	if errno != 0 {
		return errno
	}
	return nil
}
