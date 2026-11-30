//go:build linux

package main

import (
	"os"
	"syscall"
)

// ensureAndroidNetGroups adds Android/Qualcomm CONFIG_ANDROID_PARANOID_NETWORK
// supplementary groups (AID_INET=3003, AID_NET_RAW=3004, AID_NET_ADMIN=3005)
// when running as root. EFF Rayhunter's /bin/rootshell drops supplementary groups
// via setgroups([0]), which otherwise causes "socket: permission denied" on Linux 3.18.
func ensureAndroidNetGroups() {
	if os.Geteuid() != 0 {
		return
	}
	existing, _ := os.Getgroups()
	want := []int{0, 3003, 3004, 3005}
	seen := make(map[int]bool, len(existing)+len(want))
	merged := make([]int, 0, len(existing)+len(want))
	for _, g := range existing {
		if !seen[g] {
			seen[g] = true
			merged = append(merged, g)
		}
	}
	for _, g := range want {
		if !seen[g] {
			seen[g] = true
			merged = append(merged, g)
		}
	}
	_ = syscall.Setgroups(merged)
}
