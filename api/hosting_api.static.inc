<?php
/**
 * @file
 * Static copies of sites through the panel interface: what a site or a copy
 * says of the other. The two tasks are among those of every site.
 *
 * The host decides whether an account has them: without the panel's feature
 * there is none of this.
 */

/**
 * What a site says of its static copy, or a copy of its site, or NULL.
 *
 * As the panel's page of either has it.
 */
function hosting_api_static_facts($site) {
  if (!module_exists('hosting_static')) {
    return NULL;
  }
  if (!hosting_static_site_is_static($site)) {
    $row = hosting_static_copy_of($site->nid);
    return $row ? array('of' => NULL, 'copy' => hosting_api_reference($row->nid)) + hosting_api_static_run($row) : NULL;
  }
  $row = hosting_static_copy_load($site->nid);
  if (!$row) {
    return NULL;
  }
  $source = node_load($row->source_nid);
  $gone = !is_object($source) || $source->site_status == HOSTING_SITE_DELETED;
  $report = hosting_static_copy_report($row);
  $lines = array();
  foreach ($report['summary'] as $line) {
    $lines[] = hosting_api_plain($line);
  }
  return array(
    // The site it stands for: its name stays when it is gone.
    'of' => $gone ? array('nid' => NULL, 'name' => hosting_api_text($row->source_title)) : hosting_api_reference($source->nid),
    'copy' => NULL,
  ) + hosting_api_static_run($row) + array(
    'in_place_since' => hosting_api_time($row->promoted),
    // Of the site it has replaced, kept as long as the copy.
    'last_backup' => $row->backup === '' ? NULL : array(
      'name' => hosting_api_text($row->backup),
      'mb' => $row->backup_mb === '' ? NULL : (float) $row->backup_mb,
    ),
    // Whether the certificate of the site is in place on the copy.
    'certificate' => empty($row->promoted) || $row->certificate === '' ? NULL : $row->certificate === 'ok',
    'report' => $lines,
  );
}

/**
 * When a copy was made, and how that ended in the panel's words.
 */
function hosting_api_static_run($row) {
  return array(
    'made' => hosting_api_time($row->run_date),
    'complete' => $row->state === 'complete',
    'state' => hosting_api_plain(hosting_static_state_label($row)),
  );
}
