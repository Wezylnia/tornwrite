"""The libraries of the comparison, in the order that the tables list them."""

LIBRARY_ORDER = ("littlefs", "flashdb", "spiffs", "flashkv", "zephyr_nvs", "zms", "esp_idf_nvs")


def order(library):
    """Returns the position of the library in the table order. A name that is not a library of the
    comparison raises a ValueError."""
    if library not in LIBRARY_ORDER:
        raise ValueError(f"unknown library {library!r}")
    return LIBRARY_ORDER.index(library)
