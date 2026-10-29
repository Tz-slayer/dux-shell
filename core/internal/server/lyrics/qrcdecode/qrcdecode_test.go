package qrcdecode

import (
	"bytes"
	"compress/zlib"
	"testing"
)

func TestDecodeQRCRestoresEncryptedLyric(t *testing.T) {
	const source = "[1000,500]hello (1000,500)"
	var compressed bytes.Buffer
	writer := zlib.NewWriter(&compressed)
	if _, err := writer.Write([]byte(source)); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	padding := (8 - compressed.Len()%8) % 8
	plain := append(compressed.Bytes(), bytes.Repeat([]byte{0}, padding)...)
	keyBytes := []byte(qrcKey)
	key := make([]uint32, len(keyBytes))
	for index, value := range keyBytes {
		key[index] = uint32(value)
	}
	var schedule [3][16][6]byte
	if err := threeDesKeySetup(key, &schedule, "encrypt"); err != nil {
		t.Fatal(err)
	}
	ciphertext := make([]byte, len(plain))
	for offset := 0; offset < len(plain); offset += 8 {
		var block [8]byte
		if err := threeDesCrypt(plain[offset:], block[:], &schedule); err != nil {
			t.Fatal(err)
		}
		copy(ciphertext[offset:offset+8], block[:])
	}
	decoded, err := DecodeQRC(ciphertext)
	if err != nil {
		t.Fatal(err)
	}
	if string(decoded) != source {
		t.Fatalf("decoded QRC = %q, want %q", decoded, source)
	}
}

func TestDecompressQRCRejectsExpandedPayloadOverLimit(t *testing.T) {
	var compressed bytes.Buffer
	writer := zlib.NewWriter(&compressed)
	if _, err := writer.Write(bytes.Repeat([]byte("a"), maxDecodedBytes+1)); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	if _, err := decompressQRC(compressed.Bytes()); err == nil {
		t.Fatal("oversized QRC expansion was accepted")
	}
}

func TestDecompressQRCRejectsInvalidStream(t *testing.T) {
	if _, err := decompressQRC([]byte("not-zlib")); err == nil {
		t.Fatal("invalid QRC compressed stream was accepted")
	}
}
