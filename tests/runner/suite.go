package main

import (
	"fmt"
	"sort"
	"strings"
	"sync"
)

func runsuite(cfg suiteconfig, cases []testcase, categories []string) []categorysummary {
	jobs := make(chan testcase)
	results := make(chan caseresult, len(cases))

	var wg sync.WaitGroup
	for i := 0; i < cfg.jobs; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for tc := range jobs {
				results <- runcase(cfg, tc)
			}
		}()
	}

	go func() {
		for _, tc := range cases {
			jobs <- tc
		}
		close(jobs)
		wg.Wait()
		close(results)
	}()

	pendingcounts := make(map[string]int, len(categories))
	totalcounts := make(map[string]int, len(categories))
	buffered := make(map[string][]caseresult, len(categories))
	for _, tc := range cases {
		name := categoryname(tc)
		pendingcounts[name]++
		totalcounts[name]++
	}

	var orderedsummaries []categorysummary
	nextcategory := 0
	current := startprogress(categories, nextcategory, totalcounts, buffered, cfg)

	for result := range results {
		category := categoryname(result.Test)
		buffered[category] = append(buffered[category], result)
		pendingcounts[category]--
		if current.name == category {
			updatecategoryprogress(&current, len(buffered[category]))
		}

		for nextcategory < len(categories) && pendingcounts[categories[nextcategory]] == 0 {
			name := categories[nextcategory]
			summary := summarizecategory(name, buffered[name])
			orderedsummaries = append(orderedsummaries, summary)
			finishcategoryprogress(current, summary)
			nextcategory++
			current = startprogress(categories, nextcategory, totalcounts, buffered, cfg)
		}
	}

	return orderedsummaries
}

func summarizecategory(name string, results []caseresult) categorysummary {
	sort.Slice(results, func(i, j int) bool {
		return results[i].Test.Meta.Case < results[j].Test.Meta.Case
	})
	summary := categorysummary{Name: name, Results: results}
	for _, result := range results {
		if result.Passed {
			summary.PassedCases++
		} else {
			summary.FailedCases++
		}
	}
	return summary
}

func categorystatus(summary categorysummary) string {
	status := fmt.Sprintf("FAILED (%d/%d passed)", summary.PassedCases, len(summary.Results))
	if summary.FailedCases == 0 {
		status = fmt.Sprintf("ok :)    (%d passed)", summary.PassedCases)
	}
	return status
}

func printcategorymetadata(summary categorysummary, cfg suiteconfig) {
	if cfg.verbose && len(summary.Results) > 0 {
		description := strings.TrimSpace(summary.Results[0].Test.Meta.Description)
		if description != "" {
			fmt.Printf("\n%s\n\n", description)
		}
	}
	if cfg.detail && len(summary.Results) > 0 {
		details := strings.TrimSpace(summary.Results[0].Test.Meta.Details)
		if details != "" {
			fmt.Printf("%s\n\n", details)
		}
	}
}

func startprogress(categories []string, nextcategory int, totals map[string]int, buffered map[string][]caseresult, cfg suiteconfig) progressline {
	if nextcategory >= len(categories) {
		return progressline{}
	}
	name := categories[nextcategory]
	summary := summarizecategory(name, buffered[name])
	printcategorymetadata(summary, cfg)
	prefix := name + " "
	fmt.Print(prefix)
	progresscols := 58 - len(prefix)
	if progresscols < 1 {
		progresscols = 1
	}
	return progressline{
		name:         name,
		totalcases:   totals[name],
		progresscols: progresscols,
	}
}

func updatecategoryprogress(line *progressline, completed int) {
	if line.name == "" || line.totalcases <= 0 {
		return
	}
	target := completed * line.progresscols / line.totalcases
	if completed >= line.totalcases {
		target = line.progresscols
	}
	if target <= line.printedcols {
		return
	}
	fmt.Print(strings.Repeat(".", target-line.printedcols))
	line.printedcols = target
}

func finishcategoryprogress(line progressline, summary categorysummary) {
	updatecategoryprogress(&line, line.totalcases)
	fmt.Printf(" %s\n", categorystatus(summary))
}

func printsummary(summaries []categorysummary) {
	persuite := make(map[string][]categorysummary)
	var suiteorder []string
	for _, summary := range summaries {
		suite := summarysuite(summary)
		if _, ok := persuite[suite]; !ok {
			suiteorder = append(suiteorder, suite)
		}
		persuite[suite] = append(persuite[suite], summary)
	}

	fmt.Println()
	for _, suite := range suiteorder {
		printsummaryline(suite, persuite[suite])
	}
	printsummaryline("total", summaries)
	fmt.Println()
}

func summarysuite(summary categorysummary) string {
	if summary.Name == "" {
		return ""
	}
	parts := strings.SplitN(summary.Name, "/", 2)
	if len(parts) == 2 {
		return parts[0]
	}
	return ""
}

func printsummaryline(label string, summaries []categorysummary) {
	totalcases := 0
	totalpassed := 0
	passedcategories := 0
	for _, summary := range summaries {
		totalcases += len(summary.Results)
		totalpassed += summary.PassedCases
		if summary.FailedCases == 0 {
			passedcategories++
		}
	}
	failedcases := totalcases - totalpassed
	failedcategories := len(summaries) - passedcategories
	passrate := 0.0
	if totalcases > 0 {
		passrate = 100.0 * float64(totalpassed) / float64(totalcases)
	}

	fmt.Printf("%s: %d/%d tests passed", label, totalpassed, totalcases)
	if failedcases > 0 {
		fmt.Printf(" (%d failed, %d categor", failedcases, failedcategories)
		// grammar is important, dude.
		if failedcategories == 1 {
			fmt.Print("y affected")
		} else {
			fmt.Print("ies affected")
		}
		fmt.Printf(", pass rate %.1f%%) :(\n", passrate)
		return
	}

	fmt.Printf(" in %d categor", passedcategories)
	if passedcategories == 1 {
		fmt.Print("y")
	} else {
		fmt.Print("ies")
	}
	fmt.Println(" ... no failures :)")
}
