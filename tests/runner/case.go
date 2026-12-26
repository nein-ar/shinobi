package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"syscall"
	"time"
)

func runcase(cfg suiteconfig, tc testcase) caseresult {
	result := caseresult{Test: tc}

	workdir := filepath.Join(cfg.temproot, filepath.FromSlash(tc.RelPath))
	if err := os.MkdirAll(workdir, 0o755); err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("create workdir: %v", err))
	}

	if err := materializesetup(workdir, tc.Meta.Setup); err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("prepare setup: %v", err))
	}

	execdir := workdir
	if tc.Meta.Cwd != "" {
		execdir = filepath.Join(workdir, filepath.FromSlash(tc.Meta.Cwd))
		if err := os.MkdirAll(execdir, 0o755); err != nil {
			return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("prepare cwd: %v", err))
		}
	}

	makename, aliases := mkfiles(tc)
	for _, alias := range aliases {
		aliaspath := filepath.Join(workdir, filepath.FromSlash(alias))
		if err := os.MkdirAll(filepath.Dir(aliaspath), 0o755); err != nil {
			return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("prepare makefile dir: %v", err))
		}
		if err := os.WriteFile(aliaspath, []byte(tc.MakeContents), 0o644); err != nil {
			return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("write makefile: %v", err))
		}
	}

	logpath := filepath.Join(workdir, tc.Meta.Case+".log")
	runpath := filepath.Join(workdir, tc.Meta.Case+".run")
	basepath := filepath.Join(workdir, tc.Meta.Case+".base")
	diffpath := filepath.Join(workdir, tc.Meta.Case+".diff")

	command, commandstring, err := buildcommand(cfg.makepath, makename, tc)
	if err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("build command: %v", err))
	}

	env := buildenv(cfg, execdir, tc.Meta.Env)
	logdata, exitstatus, timedout, err := executecase(command, execdir, env, tc.Meta.Stdin, tc.Meta.TimeoutSeconds)
	if err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("run case: %v", err))
	}
	if timedout {
		logdata = append(logdata, []byte(fmt.Sprintf("\ntest timed out after %d seconds\n", tc.Meta.TimeoutSeconds))...)
	}

	extratmp, extratext, err := leftovertempfiles(filepath.Join(workdir, "_tmp"))
	if err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("check temp files: %v", err))
	}
	if extratmp {
		logdata = append(logdata, []byte(extratext)...)
	}

	if err := os.WriteFile(logpath, logdata, 0o644); err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("write log: %v", err))
	}

	result.ExitMatched = exitstatus == tc.Meta.ExpectedExit
	result.OutputMatched = compareoutput(tc, cfg.makepath, workdir, env, string(logdata))
	result.ExtraTmp = extratmp
	result.Passed = result.ExitMatched && result.OutputMatched && !result.ExtraTmp

	if result.Passed {
		if cfg.keep {
			_, preserveerr := preservecasedir(cfg, tc.RelPath, workdir)
			if preserveerr != nil {
				return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("preserve case: %v", preserveerr))
			}
		}
		return result
	}

	if err := os.WriteFile(runpath, []byte(commandstring), 0o644); err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("write run file: %v", err))
	}
	if tc.Meta.CompareOutput && !result.OutputMatched {
		if err := os.WriteFile(basepath, []byte(tc.ExpectedOut), 0o644); err != nil {
			return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("write base file: %v", err))
		}
		if err := writediff(basepath, logpath, diffpath); err != nil {
			return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("write diff: %v", err))
		}
	}

	_, err = preservecasedir(cfg, tc.RelPath, workdir)
	if err != nil {
		return failedcaseresult(cfg, tc, result, workdir, fmt.Sprintf("preserve failure: %v", err))
	}
	return result
}

func failedcaseresult(cfg suiteconfig, tc testcase, result caseresult, workdir, message string) caseresult {
	errorfile := filepath.Join(workdir, "runner-error.txt")
	if workdir != "" {
		_ = os.MkdirAll(workdir, 0o755)
		_ = os.WriteFile(errorfile, []byte(message+"\n"), 0o644)
		_, _ = preservecasedir(cfg, tc.RelPath, workdir)
	}
	return result
}

func materializesetup(root string, entries []setupentry) error {
	for _, entry := range entries {
		fullpath := filepath.Join(root, filepath.FromSlash(entry.Path))
		switch entry.Kind {
		case "dir":
			if err := os.MkdirAll(fullpath, 0o755); err != nil {
				return err
			}
			if mode, ok := parsemode(entry.Mode); ok {
				if err := os.Chmod(fullpath, mode); err != nil {
					return err
				}
			}
			if err := settimes(fullpath, entry.MTime); err != nil {
				return err
			}
		case "file":
			if err := os.MkdirAll(filepath.Dir(fullpath), 0o755); err != nil {
				return err
			}
			mode := fs.FileMode(0o644)
			if parsed, ok := parsemode(entry.Mode); ok {
				mode = parsed
			}
			if err := os.WriteFile(fullpath, []byte(entry.Content), mode); err != nil {
				return err
			}
			if err := settimes(fullpath, entry.MTime); err != nil {
				return err
			}
		case "symlink":
			if err := os.MkdirAll(filepath.Dir(fullpath), 0o755); err != nil {
				return err
			}
			if err := os.Symlink(entry.Target, fullpath); err != nil {
				return err
			}
		default:
			return fmt.Errorf("unsupported setup entry kind %q", entry.Kind)
		}
	}
	return nil
}

func parsemode(s string) (fs.FileMode, bool) {
	if s == "" {
		return 0, false
	}
	var mode uint32
	_, err := fmt.Sscanf(s, "%o", &mode)
	if err != nil {
		return 0, false
	}
	return fs.FileMode(mode), true
}

func settimes(path string, mtime int64) error {
	if mtime == 0 {
		return nil
	}
	ts := time.Unix(mtime, 0)
	return os.Chtimes(path, ts, ts)
}

func mkfiles(tc testcase) (string, []string) {
	if tc.Meta.Command != "" {
		return "", nil
	}
	seen := map[string]bool{}
	var names []string
	add := func(name string) {
		if name == "" || seen[name] {
			return
		}
		seen[name] = true
		names = append(names, name)
	}

	add(tc.Meta.MakefileName)

	for _, match := range makefilenamepattern.FindAllString(tc.MakeContents, -1) {
		add(match)
	}
	for _, match := range makefilenamepattern.FindAllString(tc.ExpectedOut, -1) {
		add(match)
	}
	for _, entry := range tc.Meta.Setup {
		for _, match := range makefilenamepattern.FindAllString(entry.Path, -1) {
			add(match)
		}
		for _, match := range makefilenamepattern.FindAllString(entry.Content, -1) {
			add(match)
		}
	}
	if tc.Meta.Options.Shell != "" {
		for _, match := range makefilenamepattern.FindAllString(tc.Meta.Options.Shell, -1) {
			add(match)
		}
	}
	for _, arg := range tc.Meta.Options.Args {
		for _, match := range makefilenamepattern.FindAllString(arg, -1) {
			add(match)
		}
	}

	primary := ""
	if tc.MakeContents != "" {
		defaultname := tc.Meta.Case + ".mk"
		add(defaultname)
		primary = defaultname
	}
	if len(names) > 0 {
		primary = names[0]
	}
	return primary, names
}

func buildcommand(makepath, makefilename string, tc testcase) (*exec.Cmd, string, error) {
	if tc.Meta.Command != "" {
		cmd := exec.Command("/bin/sh", "-c", tc.Meta.Command)
		return cmd, formatruncommand([]string{tc.Meta.Command}), nil
	}

	quotedmake := shellquote(makepath)

	switch tc.Meta.OptionsMode {
	case "", "argv":
		args := []string{makepath}
		if makefilename != "" {
			args = append(args, "-f", makefilename)
		}
		if tc.Meta.Options.Shell != "" && strings.TrimSpace(tc.Meta.Options.Shell) != "" {
			args = append(args, tc.Meta.Options.Shell)
		}
		args = append(args, tc.Meta.Options.Args...)
		cmd := exec.Command(args[0], args[1:]...)
		return cmd, formatruncommand(args), nil
	case "shell":
		shellcommand := quotedmake
		if makefilename != "" {
			shellcommand += " -f " + shellquote(makefilename)
		}
		if tc.Meta.Options.Shell != "" {
			shellcommand += " " + tc.Meta.Options.Shell
		}
		cmd := exec.Command("/bin/sh", "-c", shellcommand)
		return cmd, formatruncommand([]string{shellcommand}), nil
	default:
		return nil, "", fmt.Errorf("unsupported options_mode %q", tc.Meta.OptionsMode)
	}
}

func formatruncommand(args []string) string {
	if len(args) == 1 {
		return args[0] + "\n"
	}
	quoted := make([]string, 0, len(args))
	for _, arg := range args {
		quoted = append(quoted, shellquote(arg))
	}
	return strings.Join(quoted, " ") + "\n"
}

func shellquote(s string) string {
	if s == "" {
		return "''"
	}
	if !strings.ContainsAny(s, " \t\n'\"#$&;|*?()<>[]{}!~`") {
		return s
	}
	return "'" + strings.ReplaceAll(s, "'", "'\\''") + "'"
}

// had some issues, so create a stable env and prepends tests/ to path so
// we always get our make and testhelp wrappers
func buildenv(cfg suiteconfig, workdir string, deltas map[string]*string) []string {
	envmap := make(map[string]string)
	for _, entry := range os.Environ() {
		parts := strings.SplitN(entry, "=", 2)
		if len(parts) != 2 {
			continue
		}
		envmap[parts[0]] = parts[1]
	}
	// the make variables of the run that started the tests would change what a case reads,
	// so a case gets only the ones it declares
	delete(envmap, "MAKEFLAGS")
	delete(envmap, "GNUMAKEFLAGS")
	envmap["LC_ALL"] = "C"
	envmap["LANG"] = "C"
	envmap["LANGUAGE"] = "C"
	tmpdir := filepath.Join(workdir, "_tmp")
	envmap["TMPDIR"] = tmpdir
	envmap["TMP"] = tmpdir
	envmap["TEMP"] = tmpdir
	path := filepath.Join(cfg.reporoot, "tests")
	if current, ok := envmap["PATH"]; ok && current != "" {
		path += string(os.PathListSeparator) + current
	}
	envmap["PATH"] = path
	for key, value := range deltas {
		if value == nil {
			delete(envmap, key)
			continue
		}
		envmap[key] = expandenvplaceholders(*value, workdir, envmap)
	}
	keys := make([]string, 0, len(envmap))
	for key := range envmap {
		keys = append(keys, key)
	}
	sort.Strings(keys)
	env := make([]string, 0, len(keys))
	for _, key := range keys {
		env = append(env, key+"="+envmap[key])
	}
	return env
}

func expandenvplaceholders(value, workdir string, envmap map[string]string) string {
	value = strings.ReplaceAll(value, "#PWD#", filepath.ToSlash(workdir))
	value = strings.ReplaceAll(value, "#PATH#", envmap["PATH"])
	return value
}

func executecase(cmd *exec.Cmd, workdir string, env []string, stdin string, timeoutseconds int) ([]byte, int, bool, error) {
	if err := os.MkdirAll(filepath.Join(workdir, "_tmp"), 0o755); err != nil {
		return nil, 0, false, err
	}

	ctx := context.Background()
	var cancel context.CancelFunc
	if timeoutseconds > 0 {
		ctx, cancel = context.WithTimeout(ctx, time.Duration(timeoutseconds)*time.Second)
		defer cancel()
	}

	wrapped := exec.CommandContext(ctx, cmd.Path, cmd.Args[1:]...)
	wrapped.Dir = workdir
	wrapped.Env = env
	var combined bytes.Buffer
	wrapped.Stderr = &combined
	wrapped.Stdout = &combined
	if stdin != "" {
		wrapped.Stdin = strings.NewReader(stdin)
	}

	err := wrapped.Run()
	output := combined.Bytes()

	timedout := errors.Is(ctx.Err(), context.DeadlineExceeded)
	if timedout {
		return output, 14, true, nil
	}

	if err == nil {
		return output, 0, false, nil
	}

	var exiterr *exec.ExitError
	if errors.As(err, &exiterr) {
		if status, ok := exiterr.Sys().(syscall.WaitStatus); ok {
			return output, int(status), false, nil
		}
		return output, exiterr.ExitCode() << 8, false, nil
	}

	return output, 0, false, err
}

func leftovertempfiles(tmproot string) (bool, string, error) {
	entries, err := os.ReadDir(tmproot)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return false, "", nil
		}
		return false, "", err
	}
	if len(entries) == 0 {
		return false, "", nil
	}
	names := make([]string, 0, len(entries))
	for _, entry := range entries {
		names = append(names, filepath.ToSlash(filepath.Join("_tmp", entry.Name())))
	}
	sort.Strings(names)
	return true, "Leftover temporary files: " + strings.Join(names, " ") + "\n", nil
}

// we expand #PWD# because the gnu make cases use that
// placeholder from the old perl suite runner for per run work directories
// also strips clock skew issues, normalizes newlines, and optionally applies regex
// matching for some cases using that (the gnu suite, mostly in makeflags and some
// options tests).
func compareoutput(tc testcase, makepath, workdir string, env []string, actual string) bool {
	if !tc.Meta.CompareOutput || tc.Meta.OutputMode == "ignore" {
		return true
	}

	expected := expandexpectedoutput(tc.ExpectedOut, makepath, workdir, envpath(env))
	filteredactual := stripskewlines(actual)
	if filteredactual == expected {
		return true
	}

	normalizedexpected := normalizenewlines(expected)
	normalizedactual := normalizenewlines(filteredactual)
	if normalizedactual == normalizedexpected {
		return true
	}

	if tc.Meta.OutputMode != "regex" {
		return false
	}

	patterntext := strings.TrimSuffix(normalizedexpected, "\n")
	if len(patterntext) < 2 || patterntext[0] != '/' || patterntext[len(patterntext)-1] != '/' {
		return false
	}
	pattern := patterntext[1 : len(patterntext)-1]
	re, err := regexp.Compile(pattern)
	if err != nil {
		return false
	}
	return re.MatchString(actual) || re.MatchString(normalizedactual)
}

func expandexpectedoutput(expected, makepath, workdir, path string) string {
	expected = strings.ReplaceAll(expected, "#MAKE#", filepath.ToSlash(makepath))
	expected = strings.ReplaceAll(expected, "#PWD#", filepath.ToSlash(workdir))
	expected = strings.ReplaceAll(expected, "#PATH#", path)
	return expected
}

func envpath(env []string) string {
	for _, entry := range env {
		if strings.HasPrefix(entry, "PATH=") {
			return strings.TrimPrefix(entry, "PATH=")
		}
	}
	return ""
}

func stripskewlines(s string) string {
	var kept []string
	for _, line := range strings.SplitAfter(s, "\n") {
		lower := strings.ToLower(line)
		if strings.Contains(lower, "modification time") && strings.Contains(lower, "in the future") {
			continue
		}
		if strings.Contains(lower, "clock skew detected") {
			continue
		}
		kept = append(kept, line)
	}
	return strings.Join(kept, "")
}

func normalizenewlines(s string) string {
	return strings.ReplaceAll(s, "\r\n", "\n")
}

func writediff(basepath, logpath, diffpath string) error {
	diffbin, err := exec.LookPath("diff")
	if err != nil {
		message := fmt.Sprintf("Log file %s differs from base file %s\n", logpath, basepath)
		return os.WriteFile(diffpath, []byte(message), 0o644)
	}

	cmd := exec.Command(diffbin, "-u", basepath, logpath)
	output, err := cmd.CombinedOutput()
	if err != nil {
		var exiterr *exec.ExitError
		if !errors.As(err, &exiterr) {
			return err
		}
	}
	return os.WriteFile(diffpath, output, 0o644)
}
