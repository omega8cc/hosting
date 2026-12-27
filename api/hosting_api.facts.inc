<?php
/**
 * @file
 * What the panel's page of a site says beside its names: the database, the
 * certificate, the regular work, the code, CiviCRM, and what is newer.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');
module_load_include('inc', 'hosting_api', 'hosting_api.list');
module_load_include('inc', 'hosting_api', 'hosting_api.site');
module_load_include('inc', 'hosting_api', 'hosting_api.task');

/**
 * The rest of what the interface says of a site to a person who sees it.
 */
function hosting_api_site_more($site) {
  $updates = '';
  if (function_exists('hosting_tasks_extra_drupal_upgrade_line') && user_access('create drupal_upgrade task')) {
    $updates = hosting_tasks_extra_drupal_upgrade_line($site, $GLOBALS['user']);
    // Its links are the buttons of two tasks, which have places of their own.
    $updates = hosting_api_task_words(preg_replace(array('#<a\b[^>]*>.*?</a>#is', '#<br\s*/?>#i'), array('', ' '), $updates));
  }
  $own = hosting_api_is_panel($site);
  $removable = $own ? NULL : hosting_api_client_deletable($site);
  if ($removable && $removable['why'] !== NULL) {
    $removable['why'] = hosting_api_task_words($removable['why']);
  }
  return array(
    // The panel's own is nobody's to know here.
    'database' => !$own && isset($site->db_name) && $site->db_name !== '' ? hosting_api_text($site->db_name) : NULL,
    'https' => hosting_api_site_https($site),
    'cron' => hosting_api_site_cron($site),
    'git' => hosting_api_site_git($site),
    'civicrm' => hosting_api_site_civicrm($site),
    'updates' => $updates === '' ? NULL : $updates,
    'newer' => hosting_api_site_newer($site->nid, $site->site_status, $site->platform, $site->profile),
    'leftover' => hosting_site_is_leftover($site->nid),
    'remove_record' => $removable,
  );
}

/**
 * How a site is encrypted, and with which certificate.
 */
function hosting_api_site_https($site) {
  if (!module_exists('hosting_ssl')) {
    return NULL;
  }
  $words = array(HOSTING_SSL_DISABLED => 'disabled', HOSTING_SSL_ENABLED => 'enabled', HOSTING_SSL_REQUIRED => 'required');
  $status = isset($site->ssl_enabled) ? (int) $site->ssl_enabled : HOSTING_SSL_DISABLED;
  $name = $status !== HOSTING_SSL_DISABLED && !empty($site->ssl_key) ? hosting_ssl_get_key($site->ssl_key) : '';
  return array(
    'encryption' => isset($words[$status]) ? $words[$status] : NULL,
    // NULL when its record is gone.
    'certificate' => $name ? hosting_api_text($name) : NULL,
  );
}

/**
 * When the panel runs a site's cron, and why it does not.
 */
function hosting_api_site_cron($site) {
  if (!module_exists('hosting_cron')) {
    return NULL;
  }
  $every = (int) db_query('SELECT cron_interval FROM {hosting_cron} WHERE nid = :nid', array(':nid' => $site->nid))->fetchField();
  $why = NULL;
  $refused = $every ? _hosting_cron_web_refused_sites() : array();
  if (isset($refused[$site->nid])) {
    $why = _hosting_cron_gate_refuses_name($refused[$site->nid])
      ? hosting_api_text($refused[$site->nid]) . ' is a dev or temporary name, which gets no web cron.'
      : 'Web cron is off on this server.';
  }
  return array(
    // In seconds, 0 for never.
    'every' => $every,
    'last' => hosting_api_time(isset($site->last_cron) ? $site->last_cron : 0),
    'refused' => $why,
  );
}

/**
 * Where a site's code comes from.
 */
function hosting_api_site_git($site) {
  if (empty($site->git['repo_url'])) {
    return NULL;
  }
  $text = function ($name) use ($site) {
    return !empty($site->git[$name]) ? hosting_api_text($site->git[$name]) : NULL;
  };
  $address = hosting_api_git_address($site->git['repo_url']);
  $pull = module_exists('hosting_git_pull') ? _hosting_git_pull_record($site->nid) : FALSE;
  return array(
    'repository' => $address === NULL ? NULL : hosting_api_text($address),
    // There is a login in it.
    'repository_hidden' => $address === NULL,
    'folder' => $text('repo_path'),
    'docroot' => $text('repo_docroot'),
    // NULL until the first Verify has read it.
    'reference' => $text('git_ref'),
    'last_pull' => $pull ? hosting_api_time($pull->last_pull) : NULL,
  );
}

/**
 * CiviCRM on a site, but for its key.
 */
function hosting_api_site_civicrm($site) {
  if (!isset($site->civicrm_version)) {
    return NULL;
  }
  $every = NULL;
  if (isset($site->civicrm_cron_interval)) {
    // The one that counts: the panel's own when the site has none.
    $every = (int) ($site->civicrm_cron_interval ? $site->civicrm_cron_interval : variable_get('hosting_civicrm_cron_default_interval', 3600));
  }
  return array(
    'version' => hosting_api_text($site->civicrm_version),
    // In seconds, 0 for never.
    'every' => $every === NULL ? NULL : max(0, $every),
    'last' => hosting_api_time(isset($site->last_civicrm_cron) ? $site->last_civicrm_cron : 0),
    'key_is_set' => !empty($site->civicrm_sitekey),
  );
}

/**
 * A site somebody may change, for what is not told to who only sees it.
 */
function hosting_api_site_changeable($nid) {
  $site = hosting_api_node($nid, 'site');
  if (!node_access('update', $site) || hosting_api_is_panel($site)) {
    hosting_api_refuse('not_allowed');
  }
  return $site;
}

/**
 * GET sites/<nid>/civicrm-key: the key other programs reach its CiviCRM with.
 */
function hosting_api_read_civicrm_key($request) {
  $site = hosting_api_site_changeable($request['args'][0]);
  if (!isset($site->civicrm_version)) {
    hosting_api_refuse('not_found');
  }
  return array('key' => !empty($site->civicrm_sitekey) ? hosting_api_text($site->civicrm_sitekey) : NULL);
}

/**
 * GET sites/<nid>/webhook: the address a Git service calls after a push.
 */
function hosting_api_read_webhook($request) {
  $site = hosting_api_site_changeable($request['args'][0]);
  // The form shows it, or not, by rules of its own.
  $controls = hosting_api_site_form_controls($site, array());
  if (!isset($controls['git][pull_url'])) {
    hosting_api_refuse('not_found');
  }
  $record = _hosting_git_pull_record($site->nid);
  return array(
    'address' => $controls['git][pull_url']['#value'],
    'last_call' => $record && $record->last_call ? hosting_api_form_words(_hosting_git_pull_last_call_text($record)) : NULL,
    'old_address_open' => $record && $record->old_address,
  );
}

/**
 * POST sites/<nid>/remove-record: takes away the record of a site that is not
 * on the server any more. The panel refuses it while its folder is there.
 */
function hosting_api_remove_record($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  // The panel's own is never taken away here, whoever asks and wherever its
  // folder is thought to be.
  $state = hosting_api_is_panel($site) ? NULL : hosting_api_client_deletable($site);
  if (!$state) {
    hosting_api_refuse('not_allowed');
  }
  if (!$state['open']) {
    hosting_api_refuse('not_allowed', hosting_api_task_words($state['why']));
  }
  hosting_api_task_check_confirm($site, 'delete', array(), $request['body']);
  module_load_include('inc', 'node', 'node.pages');
  hosting_api_form_submit('node_delete_confirm', array($site), array(), t('Delete'), array(), array());
  if (db_query('SELECT nid FROM {node} WHERE nid = :nid', array(':nid' => $site->nid))->fetchField()) {
    throw new Exception('The delete form removed no site and gave no reason.');
  }
  return array(
    'object' => $site->nid,
    'task' => 0,
    'data' => array(
      'removed' => TRUE,
      'site' => array('nid' => (int) $site->nid, 'name' => hosting_api_text($site->title)),
    ),
  );
}

/**
 * The newer release a site could go to, or NULL.
 */
function hosting_api_site_newer($nid, $status, $platform, $profile) {
  if ($status != HOSTING_SITE_ENABLED || hosting_site_is_leftover($nid)) {
    return NULL;
  }
  $newer = hosting_api_newer_releases();
  return isset($newer[$platform][$profile]) ? $newer[$platform][$profile] : NULL;
}

/**
 * The newest release that stands ready for the sites of each platform.
 *
 * Judged once for all sites that have a platform and a profile in common: the
 * same system in a higher release, on another platform that is open to this
 * person and has the profile.
 *
 * @return array
 *   Releases, keyed by platform and by profile.
 */
function hosting_api_newer_releases() {
  $newer = &drupal_static(__FUNCTION__);
  if ($newer !== NULL) {
    return $newer;
  }
  $newer = array();
  $platforms = db_query("SELECT p.nid, k.short_name, i.version FROM {hosting_platform} p
    INNER JOIN {node} n ON n.vid = p.vid
    INNER JOIN {hosting_package_instance} i ON i.rid = p.nid AND i.platform IN (0, p.nid)
    INNER JOIN {hosting_package} k ON k.nid = i.package_id
    WHERE k.package_type = 'platform' AND i.version <> '' AND p.status <> :deleted", array(':deleted' => HOSTING_PLATFORM_DELETED))->fetchAllAssoc('nid');
  // One whose release is not known is neither older nor newer.
  $platforms = array_filter($platforms, function ($platform) {
    return preg_match('/^[0-9]/', $platform->version);
  });
  if (!$platforms) {
    return $newer;
  }
  module_load_include('inc', 'hosting_site', 'hosting_site.form');
  $open = hosting_site_open_platforms(array_keys($platforms), user_load($GLOBALS['user']->uid));
  if (!$open) {
    return $newer;
  }
  $ready = array();
  foreach (db_query("SELECT DISTINCT i.rid, i.package_id FROM {hosting_package_instance} i
    INNER JOIN {hosting_package} k ON k.nid = i.package_id
    WHERE k.package_type = 'profile' AND k.short_name <> 'hostmaster' AND i.rid IN (:open) AND i.platform IN (0, i.rid)", array(':open' => $open)) as $row) {
    $ready[$row->package_id][] = $row->rid;
  }
  foreach (db_query('SELECT DISTINCT s.platform, s.profile FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid WHERE s.status = :enabled', array(':enabled' => HOSTING_SITE_ENABLED)) as $pair) {
    if (!isset($platforms[$pair->platform]) || !isset($ready[$pair->profile])) {
      continue;
    }
    $here = $platforms[$pair->platform];
    $best = $here->version;
    foreach ($ready[$pair->profile] as $nid) {
      $there = $platforms[$nid];
      if ($there->short_name === $here->short_name && version_compare($there->version, $best, '>') && hosting_api_release_follows($here->short_name, $here->version, $there->version)) {
        $best = $there->version;
      }
    }
    if ($best !== $here->version) {
      $newer[$pair->platform][$pair->profile] = hosting_api_text($best);
    }
  }
  return $newer;
}

/**
 * Whether a site can go from one release of a system to another one.
 *
 * A Drupal site up to 7 moves within its major version alone; from 8 on an
 * update leads to the next ones.
 */
function hosting_api_release_follows($system, $from, $to) {
  return $system !== 'drupal' || (int) $from >= 8 || (int) $from === (int) $to;
}

/**
 * Leaves in a query of sites those that could go to a newer release.
 *
 * @param string|null $release
 *   This one alone.
 */
function hosting_api_sites_newer($query, $release = NULL) {
  $any = db_or();
  $some = FALSE;
  foreach (hosting_api_newer_releases() as $platform => $profiles) {
    foreach ($profiles as $profile => $best) {
      if ($release === NULL || (string) $release === $best) {
        $any->condition(db_and()->condition('s.platform', $platform)->condition('s.profile', $profile));
        $some = TRUE;
      }
    }
  }
  if (!$some) {
    return $query->where('1 = 0');
  }
  $query->condition('s.status', HOSTING_SITE_ENABLED)->condition($any);
  // Leftovers are marked by a variable each.
  $leftovers = array();
  foreach (preg_grep('/^hosting_leftover_site_[0-9]+$/D', array_keys($GLOBALS['conf'])) as $name) {
    $nid = (int) substr($name, strlen('hosting_leftover_site_'));
    if (hosting_site_is_leftover($nid)) {
      $leftovers[] = $nid;
    }
  }
  if ($leftovers) {
    $query->condition('n.nid', $leftovers, 'NOT IN');
  }
  return $query;
}

/**
 * For the overview: how many sites could go to which newer release.
 */
function hosting_api_overview_newer() {
  $releases = array();
  foreach (hosting_api_newer_releases() as $profiles) {
    foreach ($profiles as $release) {
      $releases[$release] = $release;
    }
  }
  $attention = array();
  foreach ($releases as $release) {
    $query = hosting_api_sites_newer(hosting_api_sites_query(), $release);
    $count = hosting_api_count($query);
    if (!$count) {
      continue;
    }
    $latest = array();
    foreach ($query->fields('n', array('nid'))->orderBy('n.nid', 'DESC')->range(0, 3)->execute()->fetchCol() as $nid) {
      $latest[] = array('site' => hosting_api_reference($nid));
    }
    $attention[] = array('why' => 'newer', 'release' => $release, 'count' => $count, 'latest' => $latest);
  }
  usort($attention, function ($a, $b) {
    return $a['count'] === $b['count'] ? version_compare($b['release'], $a['release']) : $b['count'] - $a['count'];
  });
  return $attention;
}

/**
 * What the account uses, as its host writes it into the panel's footer each
 * night: "Usage on <date> | Files <strong>1</strong> MB | …".
 */
function hosting_api_overview_usage() {
  $parts = explode('|', (string) variable_get('site_footer', ''));
  $date = array();
  if (!preg_match('/^\s*Usage on (\S[^<>]*)$/D', array_shift($parts), $date)) {
    return NULL;
  }
  $labels = array(
    'Files' => 'Files',
    'LiveDb' => 'Live databases',
    'DevDb' => 'Dev databases',
    '' => 'Plan',
    'CLI' => 'PHP on the command line',
    'FPM' => 'PHP for the web',
  );
  $rows = array();
  foreach ($parts as $part) {
    $found = array();
    if (preg_match('#^([^<]*)<strong>([^<]*)</strong>(.*)$#Ds', trim($part), $found) && trim($found[2]) !== '') {
      $label = trim($found[1]);
      $rows[] = array(
        'label' => isset($labels[$label]) ? $labels[$label] : hosting_api_form_words($label),
        'value' => hosting_api_form_words($found[2] . ' ' . $found[3]),
      );
    }
  }
  // As "date" of the shell writes it, with the zone of the server.
  $day = date_create(trim($date[1]));
  return $rows ? array('date' => $day ? $day->format('j M Y') : hosting_api_form_words($date[1]), 'rows' => $rows) : NULL;
}
