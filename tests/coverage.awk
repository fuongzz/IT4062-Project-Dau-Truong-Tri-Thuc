$3 == "Source" { src = $4; sub(/^.*src\//, "src/", src); next }
src !~ /^src\// { next }
{ c = $1; gsub(/ /, "", c); l = $2 + 0 }
c == "-" || l == 0 { next }
{
    k = src SUBSEP l
    if (!(k in exe)) { exe[k] = 1; total[src]++ }
    if (c !~ /^#+$/ && c !~ /^=+$/ && !(k in hit)) { hit[k] = 1; covered[src]++ }
}
END {
    for (s in total) {
        printf "%-16s %5d / %5d dong  %6.2f%%\n", s, covered[s], total[s], 100 * covered[s] / total[s]
        T += total[s]; C += covered[s]
    }
    if (T == 0) { print "KHONG CO SO LIEU COVERAGE"; exit 1 }
    printf "%-16s %5d / %5d dong  %6.2f%%\n", "TONG", C, T, 100 * C / T
    if (min != "") {
        if (C * 100 <= min * T) { print "KHONG DAT: line coverage phai > " min "%"; exit 1 }
        print "DAT: line coverage > " min "%"
    }
}