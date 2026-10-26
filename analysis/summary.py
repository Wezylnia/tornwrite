"""Integer summaries of the analysis tables: the mean, the nearest-rank percentile, the median and the
spread over the seeds. Every value is an integer, so the tables are the same on every run."""

P99_NUMERATOR = 99
P99_DENOMINATOR = 100


def mean_floor(values):
    """Returns the mean of the values, rounded down, or None when there are no values."""
    if not values:
        return None
    return sum(values) // len(values)


def nearest_rank(values, numerator=P99_NUMERATOR, denominator=P99_DENOMINATOR):
    """Returns the sample of rank ceil(numerator * n / denominator) of the sorted values, or None when
    there are no values. The default is the 99th percentile."""
    if not values:
        return None
    ordered = sorted(values)
    rank = (numerator * len(ordered) + denominator - 1) // denominator
    return ordered[rank - 1]


def median_floor(values):
    """Returns the median of the values, rounded down, or None when there are no values. The median of an
    even count is the rounded down mean of its two middle values."""
    if not values:
        return None
    ordered = sorted(values)
    middle = len(ordered) // 2
    if len(ordered) % 2 == 1:
        return ordered[middle]
    return (ordered[middle - 1] + ordered[middle]) // 2


def spread(values):
    """Returns the minimum, the median and the maximum of the values, or None when there are no values."""
    if not values:
        return None
    return (min(values), median_floor(values), max(values))
