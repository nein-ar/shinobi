package main

import (
	"errors"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
)

func main() {
	reporoot, err := findreporoot()
	if err != nil {
		die(err)
	}

	testsroot := filepath.Join(reporoot, "tests")
	defaultmake := filepath.Join(testsroot, "shin-make")
	defaultcases := filepath.Join(testsroot, "mk")
	defaultwork := filepath.Join(testsroot, "work")

	var cfg suiteconfig
	cfg.reporoot = reporoot
	cfg.casesroot = defaultcases
	cfg.makepath = defaultmake
	cfg.workroot = defaultwork
	cfg.jobs = runtime.GOMAXPROCS(0)

	flag.StringVar(&cfg.makepath, "make", cfg.makepath, "path to make executable to test")
	flag.StringVar(&cfg.workroot, "work", cfg.workroot, "directory to preserve test artifacts")
	flag.IntVar(&cfg.jobs, "j", cfg.jobs, "number of workers")
	flag.BoolVar(&cfg.keep, "keep", false, "preserve work directories for all cases including succeding ones")
	flag.BoolVar(&cfg.verbose, "verbose", false, "print category descriptions")
	flag.BoolVar(&cfg.detail, "detail", false, "print category details")
	flag.BoolVar(&cfg.list, "list", false, "list matching cases and exit")
	flag.Parse()

	if err := dropcapabilities(); err != nil {
		die(err)
	}

	if cfg.jobs <= 0 {
		cfg.jobs = runtime.GOMAXPROCS(0)
	}

	makepath, err := resolveexecutable(cfg.makepath)
	if err != nil {
		die(err)
	}
	cfg.makepath = makepath

	selectors := flag.Args()
	cases, err := discovercases(cfg.casesroot, selectors)
	if err != nil {
		die(err)
	}
	if len(cases) == 0 {
		die(errors.New("no matching extracted test cases found"))
	}

	if cfg.list {
		for _, tc := range cases {
			fmt.Println(tc.RelPath)
		}
		return
	}

	categories := orderedcategories(cases)
	suites := orderedsuites(cases)
	fmt.Printf("testing %d test cases from %d categories from %d test suites on %s %s\n",
		len(cases), len(categories), len(suites), runtime.GOOS, runtime.GOARCH)
	if err := os.RemoveAll(cfg.workroot); err != nil {
		die(err)
	}
	if err := os.MkdirAll(cfg.workroot, 0o755); err != nil {
		die(err)
	}

	temproot := filepath.Join(testsroot, ".runner")
	if err := os.RemoveAll(temproot); err != nil {
		die(err)
	}
	if err := os.MkdirAll(temproot, 0o755); err != nil {
		die(err)
	}
	cfg.temproot = temproot
	defer func() {
		if cfg.keep {
			return
		}
		_ = os.RemoveAll(temproot)
	}()

	summaries := runsuite(cfg, cases, categories)
	printsummary(summaries)
	fmt.Printf("tested %d test cases from %d categories from %d test suites on %s %s\n",
		len(cases), len(categories), len(suites), runtime.GOOS, runtime.GOARCH)
	fmt.Printf("logs in tests/work \n")

	failed := 0
	for _, summary := range summaries {
		failed += summary.FailedCases
	}
	if failed > 0 {
		os.Exit(1)
	}
}

func findreporoot() (string, error) {
	wd, err := os.Getwd()
	if err != nil {
		return "", err
	}

	for dir := wd; ; dir = filepath.Dir(dir) {
		if isdir(filepath.Join(dir, "tests", "mk")) && isdir(filepath.Join(dir, "tests", "runner")) {
			return dir, nil
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			return "", errors.New("could not locate repository root")
		}
	}
}

func isdir(path string) bool {
	info, err := os.Stat(path)
	return err == nil && info.IsDir()
}

func die(err error) {
	fmt.Fprintln(os.Stderr, err)
	os.Exit(1)
}
