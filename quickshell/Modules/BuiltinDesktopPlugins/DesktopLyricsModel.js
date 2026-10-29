.pragma library

function windowStartFor(activeIndex) {
    return Number.isInteger(activeIndex) && activeIndex > 1 ? activeIndex - 1 : 0;
}

function isCurrentRebase(revision, currentRevision) {
    return revision === currentRevision;
}
