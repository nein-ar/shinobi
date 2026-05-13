package main

import (
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"syscall"
	"time"
)
//this is a replacement for GNU's thelp.pl from their test suite.

func main() {
	args := os.Args[1:]
	quiet := false
	timeout := 10 * time.Second

	if len(args) > 0 && args[0] == "-q" {
		quiet = true
		args = args[1:]
	}

	for len(args) > 0 {
		if len(args) < 2 {
			die("Missing value for " + args[0])
		}
		op, arg := args[0], args[1]
		args = args[2:]

		nextTimeout, handled := runOp(quiet, timeout, op, arg)
		timeout = nextTimeout
		if handled {
			continue
		}
		die(fmt.Sprintf("Invalid command: %s %s", op, arg))
	}
}

func runOp(quiet bool, timeout time.Duration, op, arg string) (time.Duration, bool) {
	switch op {
	case "out":
		fmt.Println(arg)
	case "raw":
		fmt.Print(arg)
	case "env":
		if !quiet {
			fmt.Printf("%s=", arg)
		}
		if value, ok := os.LookupEnv(arg); ok {
			fmt.Println(value)
		} else {
			fmt.Println("<unset>")
		}
	case "file":
		if !quiet {
			fmt.Printf("file %s\n", arg)
		}
		f, err := os.Create(arg)
		if err != nil {
			die(fmt.Sprintf("%s: open: %v", arg, err))
		}
		if err := f.Close(); err != nil {
			die(fmt.Sprintf("%s: close: %v", arg, err))
		}
	case "exist":
		if _, err := os.Stat(arg); err != nil {
			die(fmt.Sprintf("%s: file should exist: %v", arg, err))
		}
		if !quiet {
			fmt.Printf("exist %s\n", arg)
		}
	case "noexist":
		if _, err := os.Stat(arg); err == nil {
			die(fmt.Sprintf("%s: file exists", arg))
		} else if !os.IsNotExist(err) {
			die(fmt.Sprintf("%s: stat: %v", arg, err))
		}
		if !quiet {
			fmt.Printf("noexist %s\n", arg)
		}
	case "dir":
		if !quiet {
			fmt.Printf("dir %s\n", arg)
		}
		if err := os.Mkdir(arg, 0o755); err != nil {
			die(fmt.Sprintf("%s: mkdir: %v", arg, err))
		}
	case "rm":
		info, err := os.Stat(arg)
		if err != nil {
			die(fmt.Sprintf("%s: not file or directory: %v", arg, err))
		}
		if info.IsDir() {
			if err := os.Remove(arg); err != nil {
				die(fmt.Sprintf("%s: rmdir: %v", arg, err))
			}
		} else {
			if err := os.Remove(arg); err != nil {
				die(fmt.Sprintf("%s: unlink: %v", arg, err))
			}
		}
		if !quiet {
			fmt.Printf("rm %s\n", arg)
		}
	case "tmout":
		secs, err := strconv.Atoi(arg)
		if err != nil {
			die(fmt.Sprintf("tmout %s: %v", arg, err))
		}
		if !quiet {
			fmt.Printf("tmout %s\n", arg)
		}
		return time.Duration(secs) * time.Second, true
	case "wait":
		deadline := time.Now().Add(timeout)
		for {
			if _, err := os.Stat(arg); err == nil {
				if !quiet {
					fmt.Printf("wait %s\n", arg)
				}
				return timeout, true
			}
			if time.Now().After(deadline) {
				die(fmt.Sprintf("wait %s: timeout after %d seconds", arg, int(timeout/time.Second)-1))
			}
			time.Sleep(100 * time.Millisecond)
		}
	case "sleep":
		secs, err := strconv.Atoi(arg)
		if err != nil {
			die(fmt.Sprintf("sleep %s: %v", arg, err))
		}
		time.Sleep(time.Duration(secs) * time.Second)
		if !quiet {
			fmt.Printf("sleep %s\n", arg)
		}
	case "term":
		pid, err := strconv.Atoi(arg)
		if err != nil {
			die(fmt.Sprintf("term %s: %v", arg, err))
		}
		if !quiet {
			fmt.Printf("term %s\n", arg)
		}
		proc, err := os.FindProcess(pid)
		if err != nil {
			die(fmt.Sprintf("term %s: %v", arg, err))
		}
		if err := proc.Signal(syscall.SIGTERM); err != nil {
			die(fmt.Sprintf("term %s: %v", arg, err))
		}
	case "fail":
		code, err := strconv.Atoi(arg)
		if err != nil {
			die(fmt.Sprintf("fail %s: %v", arg, err))
		}
		if !quiet {
			fmt.Printf("fail %s\n", arg)
		}
		os.Exit(code)
	default:
		return timeout, false
	}
	return timeout, true
}

func die(message string) {
	fmt.Fprintln(os.Stderr, filepath.ToSlash(message))
	os.Exit(1)
}
