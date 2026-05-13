package main

import (
	"encoding/json"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strings"
)

func resolveexecutable(path string) (string, error) {
	if filepath.IsAbs(path) {
		if _, err := os.Stat(path); err != nil {
			return "", fmt.Errorf("missing make binary %q: %w", path, err)
		}
		return path, nil
	}

	if strings.Contains(path, string(filepath.Separator)) {
		abs, err := filepath.Abs(path)
		if err != nil {
			return "", err
		}
		if _, err := os.Stat(abs); err != nil {
			return "", fmt.Errorf("missing make binary %q: %w", abs, err)
		}
		return abs, nil
	}

	resolved, err := exec.LookPath(path)
	if err != nil {
		return "", err
	}
	return resolved, nil
}

func discovercases(root string, selectors []string) ([]testcase, error) {
	var cases []testcase
	err := filepath.WalkDir(root, func(path string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if d.IsDir() || filepath.Base(path) != "test.json" {
			return nil
		}

		casedir := filepath.Dir(path)
		reldir, err := filepath.Rel(root, casedir)
		if err != nil {
			return err
		}
		reldir = filepath.ToSlash(reldir)

		metabytes, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		var meta casemetadata
		if err := json.Unmarshal(metabytes, &meta); err != nil {
			return fmt.Errorf("decode %s: %w", path, err)
		}

		if !matchesselectors(reldir, meta.Category, meta.Case, selectors) {
			return nil
		}

		mkbytes, err := os.ReadFile(filepath.Join(casedir, "mk"))
		if err != nil {
			return err
		}
		outbytes, err := os.ReadFile(filepath.Join(casedir, "out"))
		if err != nil {
			return err
		}

		cases = append(cases, testcase{
			Meta:         meta,
			RelPath:      reldir,
			MakeContents: string(mkbytes),
			ExpectedOut:  string(outbytes),
		})
		return nil
	})
	if err != nil {
		return nil, err
	}

	sort.Slice(cases, func(i, j int) bool {
		leftsuite := suitename(cases[i])
		rightsuite := suitename(cases[j])
		if leftsuite != rightsuite {
			return leftsuite < rightsuite
		}
		if cases[i].Meta.Category == cases[j].Meta.Category {
			return cases[i].Meta.Case < cases[j].Meta.Case
		}
		return cases[i].Meta.Category < cases[j].Meta.Category
	})
	return cases, nil
}

func matchesselectors(relpath, category, casename string, selectors []string) bool {
	if len(selectors) == 0 {
		return true
	}

	fullname := category + "/" + casename
	for _, selector := range selectors {
		selector = filepath.ToSlash(selector)
		if relpath == selector || fullname == selector || category == selector || casename == selector {
			return true
		}
		if strings.HasPrefix(relpath, selector+"/") || strings.HasPrefix(fullname, selector+"/") {
			return true
		}
		if strings.Contains(relpath, selector) || strings.Contains(fullname, selector) {
			return true
		}
	}
	return false
}

func orderedcategories(cases []testcase) []string {
	seen := make(map[string]bool, len(cases))
	var categories []string
	for _, tc := range cases {
		name := categoryname(tc)
		if seen[name] {
			continue
		}
		seen[name] = true
		categories = append(categories, name)
	}
	return categories
}

func orderedsuites(cases []testcase) []string {
	seen := make(map[string]bool, len(cases))
	var suites []string
	for _, tc := range cases {
		name := suitename(tc)
		if seen[name] {
			continue
		}
		seen[name] = true
		suites = append(suites, name)
	}
	return suites
}

func categoryname(tc testcase) string {
	if tc.Meta.Suite == "" {
		return tc.Meta.Category
	}
	return tc.Meta.Suite + "/" + tc.Meta.Category
}

func suitename(tc testcase) string {
	return tc.Meta.Suite
}
