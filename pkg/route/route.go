// Package route picks the lowest-latency REACHABLE GameLink server. Servers that
// cannot be reached (for example foreign servers when only domestic internet
// works) simply time out and are skipped, so a user with a domestic-only
// connection automatically ends up on a domestic server.
package route

import (
	"context"
	"errors"
	"net/http"
	"sort"
	"sync"
	"time"
)

type Result struct {
	URL string
	RTT time.Duration // median of successful samples
	Err error
}

// Probe measures every server in parallel (`samples` requests each, sequential per
// server) against GET <URL>/v1/ping, and returns results sorted: reachable by
// ascending RTT first, unreachable last.
func Probe(ctx context.Context, client *http.Client, urls []string, samples int, perTry time.Duration) []Result {
	if samples < 1 {
		samples = 3
	}
	out := make([]Result, len(urls))
	var wg sync.WaitGroup
	for i, u := range urls {
		wg.Add(1)
		go func(i int, u string) {
			defer wg.Done()
			var rtts []time.Duration
			var lastErr error
			for s := 0; s < samples; s++ {
				d, err := once(ctx, client, u, perTry)
				if err != nil {
					lastErr = err
					if ctx.Err() != nil {
						break
					}
					continue
				}
				rtts = append(rtts, d)
			}
			if len(rtts) == 0 {
				out[i] = Result{URL: u, Err: errors.Join(errors.New("unreachable"), lastErr)}
				return
			}
			sort.Slice(rtts, func(a, b int) bool { return rtts[a] < rtts[b] })
			out[i] = Result{URL: u, RTT: rtts[len(rtts)/2]}
		}(i, u)
	}
	wg.Wait()
	sort.SliceStable(out, func(a, b int) bool {
		if (out[a].Err == nil) != (out[b].Err == nil) {
			return out[a].Err == nil
		}
		return out[a].RTT < out[b].RTT
	})
	return out
}

func once(ctx context.Context, c *http.Client, base string, to time.Duration) (time.Duration, error) {
	ctx, cancel := context.WithTimeout(ctx, to)
	defer cancel()
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, base+"/v1/ping", nil)
	if err != nil {
		return 0, err
	}
	t0 := time.Now()
	resp, err := c.Do(req)
	if err != nil {
		return 0, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return 0, errors.New(resp.Status)
	}
	return time.Since(t0), nil
}

// Best returns the fastest reachable server.
func Best(rs []Result) (Result, error) {
	if len(rs) == 0 || rs[0].Err != nil {
		return Result{}, errors.New("no reachable GameLink server (try a domestic server or LAN mode)")
	}
	return rs[0], nil
}
