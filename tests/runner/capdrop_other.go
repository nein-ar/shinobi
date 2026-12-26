//go:build !linux

package main

// no capability sets to clear on this system: the runner has none to drop.
func dropcapabilities() error {
	return nil
}
