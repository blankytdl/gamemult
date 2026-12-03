// gl-release: offline release tooling.  The private key never leaves the machine that signs releases.
//
//	gl-release keygen  -out release.key           prints the public key (pin it in update/pinned_keys.txt)
//	gl-release manifest -version 1.2.3 -base https://example.org/dl -notes "..." file1 file2 ... > latest.json
//	gl-release sign -key release.key latest.json   writes latest.json.sig
//	gl-release verify -pub <hex> latest.json       checks latest.json against latest.json.sig
package main

import (
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"time"

	"github.com/gamelink/gamelink/pkg/update"
)

func die(f string, a ...any) { fmt.Fprintf(os.Stderr, f+"\n", a...); os.Exit(1) }

func main() {
	if len(os.Args) < 2 {
		die("usage: gl-release keygen|manifest|sign|verify ...")
	}
	args := os.Args[2:]
	switch os.Args[1] {
	case "keygen":
		fs := flag.NewFlagSet("keygen", flag.ExitOnError)
		out := fs.String("out", "release.key", "private key file (hex seed, mode 0600)")
		fs.Parse(args)
		if _, err := os.Stat(*out); err == nil {
			die("%s exists; refusing to overwrite a release key", *out)
		}
		pub, priv, _ := ed25519.GenerateKey(rand.Reader)
		if err := os.WriteFile(*out, []byte(hex.EncodeToString(priv.Seed())+"\n"), 0o600); err != nil {
			die("%v", err)
		}
		fmt.Println(hex.EncodeToString(pub))
	case "manifest":
		fs := flag.NewFlagSet("manifest", flag.ExitOnError)
		ver := fs.String("version", "", "x.y.z")
		base := fs.String("base", "", "https URL the files will be served from")
		notes := fs.String("notes", "", "release notes")
		min := fs.String("min-version", "", "oldest version that may update directly")
		fs.Parse(args)
		m := update.Manifest{Version: *ver, Released: time.Now().Unix(), Notes: *notes, MinVersion: *min}
		for _, p := range fs.Args() {
			b, err := os.ReadFile(p)
			if err != nil {
				die("%v", err)
			}
			s := sha256.Sum256(b)
			m.Files = append(m.Files, update.File{Name: filepath.Base(p), URL: *base + "/" + filepath.Base(p), SHA256: hex.EncodeToString(s[:]), Size: int64(len(b))})
		}
		out, _ := json.MarshalIndent(m, "", "  ")
		if _, err := update.Verify(out, make([]byte, 64), nil); err == nil {
			die("unreachable")
		}
		fmt.Println(string(out))
	case "sign":
		fs := flag.NewFlagSet("sign", flag.ExitOnError)
		key := fs.String("key", "release.key", "private key file")
		fs.Parse(args)
		if fs.NArg() != 1 {
			die("usage: gl-release sign -key release.key latest.json")
		}
		kb, err := os.ReadFile(*key)
		seed, err2 := hex.DecodeString(string(kb[:min(len(kb), 64)]))
		if err != nil || err2 != nil || len(seed) != 32 {
			die("cannot read the release key")
		}
		priv := ed25519.NewKeyFromSeed(seed)
		m, err := os.ReadFile(fs.Arg(0))
		if err != nil {
			die("%v", err)
		}
		if _, err := update.Verify(m, ed25519.Sign(priv, m), []ed25519.PublicKey{priv.Public().(ed25519.PublicKey)}); err != nil {
			die("refusing to sign an invalid manifest: %v", err)
		}
		if err := os.WriteFile(fs.Arg(0)+".sig", []byte(hex.EncodeToString(ed25519.Sign(priv, m))+"\n"), 0o644); err != nil {
			die("%v", err)
		}
		fmt.Println("wrote", fs.Arg(0)+".sig")
	case "verify":
		fs := flag.NewFlagSet("verify", flag.ExitOnError)
		pub := fs.String("pub", "", "hex public key")
		fs.Parse(args)
		keys, err := update.ParseKeys(*pub)
		if err != nil || fs.NArg() != 1 {
			die("usage: gl-release verify -pub <hex> latest.json")
		}
		m, _ := os.ReadFile(fs.Arg(0))
		s, _ := os.ReadFile(fs.Arg(0) + ".sig")
		mf, err := update.Verify(m, s, keys)
		if err != nil {
			die("INVALID: %v", err)
		}
		fmt.Println("valid: version", mf.Version)
	default:
		die("unknown command")
	}
}

func min(a, b int) int {
	if b < a {
		return b
	}
	return a
}
