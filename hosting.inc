<?php

/**
 * @file
 *
 * General purpose Hosting module functions.
 *
 * These can be used by both the frontend Hosting module and drush commands.
 */

/**
 * Check if a hostname provided is an ip address.
 *
 * @param string $hostname
 *   The hostname to check.
 *
 * @return bool
 *   TRUE is the $hostname is a valid IP address, FALSE otherwise.
 */
function _hosting_valid_ip($hostname) {
  return is_string(inet_pton($hostname));
}

/**
 * Check if the FQDN provided is valid.
 *
 * @param string $fqdn
 *   The Fully Qualified Domain Name (FQDN) to validate.
 *
 * @return int
 *   An integer greater than 0 if the $fqdn is valid, or 0 or FALSE if it not
 *   valid.
 */
function _hosting_valid_fqdn($fqdn) {
  // Regex is an implementation of RFC1035, a little relaxed to allow
  // commonly registered hostnames (e.g. domains starting with digits)
  // original: return preg_match("/^([a-z0-9]([a-z0-9-]*[a-z0-9])?\.?)+$/i", $fqdn);
  //
  // We don't allow IPs here.
  //
  if (function_exists('idna_convert_encode')) {
    $fqdn = idna_convert_encode($fqdn);
  }
  if (preg_match("/\.(?:host8|boa|aegir|o8)\.(?:biz|io|cc)$/i", $fqdn)) {
    // Allow any number of subdomain labels before the node label,
    // require one node label (o/m/v/a/b + digits) somewhere before the tail,
    // allow more labels after it, then the fixed tail.
    return (
      preg_match(
        "/^(?:[a-z0-9](?:[a-z0-9-]*[a-z0-9])?\.)*" .
        "((?:m|v|o)[1-9]|(?:a|b|m|v|o)[0-9]{1,12})([a-z0-9]*)?" .
        "(?:\.[a-z0-9](?:[a-z0-9-]*[a-z0-9])?)*" .
        "\.(?:host8|boa|aegir|o8)\.(?:biz|io|cc)$/i",
        $fqdn
      )
      && !preg_match("/[-.]{2,}/", $fqdn)
    );
  }
  else {
    if (!preg_match("/^([a-z0-9]+\.)?xn--/", $fqdn) && preg_match("/[-]{2,}/", $fqdn)) {
      return FALSE;
    }
    else {
      return (preg_match("/^([a-z0-9]([a-z0-9-]*[a-z0-9])?\.?)+[a-z0-9]+$/", $fqdn) &&
              preg_match("/[a-z]+/", $fqdn) &&
             !preg_match("/[.]{2,}/", $fqdn));
    }
  }
}

/**
 * Check if the FQDN provided is valid.
 *
 * This is a different function because wildcards are not part of the
 * RFC and may not be allowed everywhere. For example, the main site
 * title shouldn't have a wildcard entry.
 *
 * @param string $fqdn
 *   The Fully Qualified Domain Name (FQDN) to validate.
 *
 * @return bool
 *   TRUE if the $fqdn is valid, or FALSE if it not valid.
 */
function _hosting_valid_fqdn_wildcard($fqdn) {
  // Regex is an implementation of RFC1035, but allows "star" for wildcards.
  //return preg_match("/^(\*\.)?([a-z0-9]([a-z0-9-]*[a-z0-9])?\.?)+$/i", $fqdn) &&
  //  !preg_match("/^(\*\.)[^.]*$/", $fqdn); // don't allow wildcards on TLDs
  //
  // We don't allow IPs here.
  //
  if (function_exists('idna_convert_encode')) {
    $fqdn = idna_convert_encode($fqdn);
  }
  if (preg_match("/\.(?:host8|boa|aegir|o8)\.(?:biz|io|cc)$/i", $fqdn)) {
    // Allow any number of subdomain labels before the node label,
    // require one node label (o/m/v/a/b + digits) somewhere before the tail,
    // allow more labels after it, then the fixed tail.
    return (
      preg_match(
        "/^(?:[a-z0-9](?:[a-z0-9-]*[a-z0-9])?\.)*" .
        "((?:m|v|o)[1-9]|(?:a|b|m|v|o)[0-9]{1,12})([a-z0-9]*)?" .
        "(?:\.[a-z0-9](?:[a-z0-9-]*[a-z0-9])?)*" .
        "\.(?:host8|boa|aegir|o8)\.(?:biz|io|cc)$/i",
        $fqdn
      )
      && !preg_match("/[-.]{2,}/", $fqdn)
    );
  }
  else {
    if (!preg_match("/^([a-z0-9]+\.)?xn--/", $fqdn) && preg_match("/[-]{2,}/", $fqdn)) {
      return FALSE;
    }
    else {
      return (preg_match("/^(\*\.)?([a-z0-9]([a-z0-9-]*[a-z0-9])?\.?)+[a-z0-9]+$/", $fqdn) &&
              preg_match("/[a-z]+/", $fqdn) &&
             !preg_match("/[.]{2,}/", $fqdn) &&
             !preg_match("/^(\*\.)[a-z]+$/", $fqdn) &&
             !preg_match("/^(\*\.)[^.]*$/", $fqdn) &&
             !preg_match("/^(\*\.)[a-z]{3}\.[a-z]{2}$/", $fqdn));
    }
  }
}

/**
 * Check if the FQDN or IP provided is valid.
 */
function _hosting_valid_fqdn_ip($fqdn) {
  # regex is an implementation of RFC1035
  #
  # We allow IPs here.
  #
  return (preg_match("/^([a-z0-9]([a-z0-9-]*[a-z0-9])?\.?)+[a-z0-9]+$/", $fqdn) &&
         !preg_match("/[.]{2,}/", $fqdn));
}

/**
 * Format a timestamp as a string in a friendly way.
 *
 * @param int $ts
 *   The timestamp to format as a an interval.
 * @param bool $ago
 *   FALSE for the bare interval, without the trailing 'ago'.
 *
 * @return string
 *   Returns a string representing the given timestamp:
 *   - If the timestamp is the current time: 'Now'.
 *   - If the timestamp is 0 or FALSE: 'Never'
 *   - Otherwise formatted as 'X ago' where 'X' is for example 1 year or 1
 *     minute etc.; the bare 'X' when $ago is FALSE, which is what the panel's
 *     table cells ask for so a narrow column does not wrap.
 *
 * @see format_interval()
 */
function hosting_format_interval($ts, $ago = TRUE) {
  if ($ts == REQUEST_TIME) {
    return t('Now');
  }
  if ($ts <= 1) {
    // Treats the UNIX EPOCH as never.
    return t('Never');
  }

  if (!$ago) {
    return format_interval(REQUEST_TIME - $ts, 1);
  }
  return t("@interval ago", array("@interval" => format_interval(REQUEST_TIME - $ts, 1)));
}

/**
 * Make a path canonical.
 *
 * This removes duplicate slashes, trailing slashes and /./ occurences. It does
 * not (yet?) resolve .. instances.
 */
function hosting_path_normalize($path) {
  return rtrim(preg_replace('/(\/\/*\.)?\/\/*/', '/', $path), '/');
}

/**
 * Shim to preserve API stability. Deprecated. Use hosting_get_hostmaster_site_nid().
 *
 * @deprecated
 */
function hosting_get_hostmaster_nid() {
  return hosting_get_hostmaster_site_nid();
}

/**
 * Helper function to get the node ID of the Aegir front-end site.
 */
function hosting_get_hostmaster_site_nid() {
  return variable_get('aegir_hostmaster_site_nid', NULL);
}

/**
 * Helper function to get the node ID of the Aegir platform.
 */
function hosting_get_hostmaster_platform_nid() {
  $hostmaster_site = node_load(hosting_get_hostmaster_site_nid());
  if (!is_null($hostmaster_site) && isset($hostmaster_site->platform)) {
    return $hostmaster_site->platform;
  }
}

/**
 * The panel's own sites, keyed by number.
 *
 * Known three ways: by the variable, which can be empty or out of date, by the
 * context "hostmaster", and by the panel's profile. There is one, but for a
 * record that a broken move of the panel has left. No task removes such a
 * record, as its Delete could meet the living panel: the host takes its folder
 * off the server, and then the record at its own delete page.
 */
function hosting_panel_sites() {
  $sites = &drupal_static(__FUNCTION__);
  if (!isset($sites)) {
    // The context is read as it stands: hosting_context_nid() imports an alias
    // where it finds no line.
    $nids = db_query("SELECT s.nid FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid INNER JOIN {hosting_package} p ON p.nid = s.profile WHERE s.status <> :deleted AND p.short_name = 'hostmaster' UNION SELECT c.nid FROM {hosting_context} c INNER JOIN {node} m ON m.nid = c.nid AND m.type = 'site' WHERE c.name = 'hostmaster'", array(':deleted' => HOSTING_SITE_DELETED))->fetchCol();
    $nids[] = (int) hosting_get_hostmaster_site_nid();
    $sites = array_fill_keys(array_filter($nids), TRUE);
  }
  return $sites;
}

/**
 * The platforms the panel runs on, keyed by number.
 *
 * They are no place for a site, whatever a form lists. Told by their folder and
 * by the panel's site on them: the variable that names that site can be empty,
 * or name a record that is gone.
 */
function hosting_panel_platforms() {
  $panels = &drupal_static(__FUNCTION__);
  if (!isset($panels)) {
    $panels = array();
    foreach (db_query('SELECT p.nid, p.publish_path FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid') as $row) {
      if (rtrim($row->publish_path, '/') === DRUPAL_ROOT) {
        $panels[$row->nid] = TRUE;
      }
    }
    $panels += array_fill_keys(db_query("SELECT DISTINCT s.platform FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid INNER JOIN {hosting_package} p ON p.nid = s.profile WHERE s.status <> :deleted AND p.short_name = 'hostmaster'", array(':deleted' => HOSTING_SITE_DELETED))->fetchCol(), TRUE);
  }
  return $panels;
}
