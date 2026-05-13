package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"regexp"
)

var makefilenamepattern = regexp.MustCompile(`\bt\d{3}\.mk\b`)

type optionvalue struct {
	Shell string
	Args  []string
}

func (o *optionvalue) UnmarshalJSON(data []byte) error {
	data = bytes.TrimSpace(data)
	if len(data) == 0 || bytes.Equal(data, []byte("null")) {
		return nil
	}

	switch data[0] {
	case '[':
		return json.Unmarshal(data, &o.Args)
	case '"':
		return json.Unmarshal(data, &o.Shell)
	default:
		return fmt.Errorf("unsupported options value: %s", string(data))
	}
}

type setupentry struct {
	Kind    string `json:"kind"`
	Mode    string `json:"mode"`
	MTime   int64  `json:"mtime"`
	Path    string `json:"path"`
	Content string `json:"content"`
	Target  string `json:"target"`
}

type casemetadata struct {
	Case           string             `json:"case"`
	Category       string             `json:"category"`
	Command        string             `json:"command"`
	CompareOutput  bool               `json:"compare_output"`
	Cwd            string             `json:"cwd"`
	Description    string             `json:"description"`
	Details        string             `json:"details"`
	Env            map[string]*string `json:"env"`
	ExpectedExit   int                `json:"expected_exit"`
	MakefileName   string             `json:"makefile_name"`
	Options        optionvalue        `json:"options"`
	OptionsMode    string             `json:"options_mode"`
	OutputMode     string             `json:"output_mode"`
	Setup          []setupentry       `json:"setup"`
	Stdin          string             `json:"stdin"`
	Suite          string             `json:"suite"`
	TimeoutSeconds int                `json:"timeout_seconds"`
}

type testcase struct {
	Meta         casemetadata
	RelPath      string
	MakeContents string
	ExpectedOut  string
}

type suiteconfig struct {
	reporoot  string
	casesroot string
	makepath  string
	workroot  string
	temproot  string
	jobs      int
	keep      bool
	verbose   bool
	detail    bool
	list      bool
}

type caseresult struct {
	Test          testcase
	Passed        bool
	ExitMatched   bool
	OutputMatched bool
	ExtraTmp      bool
}

type categorysummary struct {
	Name        string
	Results     []caseresult
	PassedCases int
	FailedCases int
}

type progressline struct {
	name         string
	totalcases   int
	progresscols int
	printedcols  int
}
