# Sourced by the tests: saying what is being tested, and what is expected.
export LC_ALL=C.UTF-8
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_STATE_HOME BIBTERM_DATA VISUAL EDITOR

step() { echo "- $1"; current=$1; }
fail() { echo "FAILED: $current: $1"; exit 1; }
has() { printf '%s\n' "$1" | grep -qF -- "$2" || fail "expected '$2' in: $1"; }
hasnt() { if printf '%s\n' "$1" | grep -qF -- "$2"; then fail "did not expect '$2' in: $1"; fi; }
refused() { if out=$("$@" 2>&1); then fail "should have been refused: $*"; fi; }

# For the end. The engine may still be reading documents in the background, and write while this removes.
clean_up() {
    jobs -p > "$work/jobs"  # not $(jobs -p), which is empty in some shells
    kill ${helpers:-} $(cat "$work/jobs") 2> /dev/null || true
    for i in 1 2 3 4 5; do rm -rf "$work" 2> /dev/null && return; sleep 0.3; done
}

# A PDF of one page. Arguments: file, title, text.
make_pdf() {
    cat > "$1" <<EOF
%PDF-1.4
1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj
2 0 obj <</Type/Pages/Count 1/Kids[4 0 R]>> endobj
3 0 obj <</Type/Font/Subtype/Type1/BaseFont/Helvetica>> endobj
4 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>/Contents 5 0 R
  /Annots[<</Type/Annot/Subtype/Text/Rect[9 9 20 20]/Contents(check this)>>]>> endobj
5 0 obj <</Length $((84 + ${#2} + ${#3}))>> stream
BT /F1 20 Tf 50 700 Td ($2) Tj
/F1 10 Tf 0 -40 Td ($3) Tj
0 -20 Td (Page one ends here.) Tj ET
endstream endobj
trailer <</Root 1 0 R>>
EOF
}
