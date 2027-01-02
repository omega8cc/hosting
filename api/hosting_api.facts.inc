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
module_load_include('inc', 'hosting_api', 'hosting_api.static');
module_load_include('inc', 'hosting_api', 'hosting_api.newer');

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
    'newer' => hosting_api_site_newer($site->nid, $site->site_status),
    'leftover' => hosting_site_is_leftover($site->nid),
    'static_copy' => hosting_api_static_facts($site),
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
    $words = array(
      'name' => hosting_api_text($refused[$site->nid]) . ' is a dev or temporary name, which gets no web cron.',
      'copy' => 'This account is a copy, held until it takes over from its original.',
    );
    $held = _hosting_cron_refused_why($refused[$site->nid]);
    $why = isset($words[$held]) ? $words[$held] : 'Cron is off on this server.';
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
  // When a task ran is for who may list tasks.
  $pull = module_exists('hosting_git_pull') && user_access('access task logs') ? _hosting_git_pull_record($site->nid) : FALSE;
  return array(
    'repository' => $address === NULL ? NULL : hosting_api_text($address),
    // There is a login in it.
    'repository_hidden' => $address === NULL,
    'folder' => $text('repo_path'),
    'docroot' => $text('repo_docroot'),
    // NULL until the first Verify has read it.
    'reference' => $text('git_ref'),
    'reference_kind' => hosting_api_git_kind($site->git),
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
  return hosting_api_webhook($site->nid, $controls['git][pull_url']['#value']);
}

/**
 * What is said of the webhook of a site or platform.
 */
function hosting_api_webhook($nid, $address) {
  $record = _hosting_git_pull_record($nid);
  return array(
    'address' => $address,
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
function hosting_api_site_newer($nid, $status) {
  if ($status != HOSTING_SITE_ENABLED) {
    return NULL;
  }
  $newer = hosting_api_newer_of(array($nid));
  return $newer ? $newer[$nid]['release'] : NULL;
}

/**
 * For the overview: how many sites could go to which newer release, for the
 * releases most of them could go to.
 */
function hosting_api_overview_newer($most) {
  $query = hosting_api_newer_only(hosting_api_sites_query()->condition('s.status', HOSTING_SITE_ENABLED));
  $nids = $query->fields('n', array('nid'))->orderBy('n.nid', 'DESC')->execute()->fetchCol();
  $newer = hosting_api_newer_of($nids);
  $sites = array();
  foreach ($nids as $nid) {
    // Its row can have gone since the question before.
    if (isset($newer[$nid])) {
      $sites[$newer[$nid]['release']][] = $nid;
    }
  }
  uksort($sites, function ($a, $b) use ($sites) {
    return count($sites[$a]) === count($sites[$b]) ? version_compare($b, $a) : count($sites[$b]) - count($sites[$a]);
  });
  $attention = array();
  foreach (array_slice($sites, 0, $most, TRUE) as $release => $some) {
    $latest = array();
    foreach (array_slice($some, 0, 3) as $nid) {
      $latest[] = array('site' => hosting_api_reference($nid));
    }
    $attention[] = array('why' => 'newer', 'release' => (string) $release, 'count' => count($some), 'latest' => $latest);
  }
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
