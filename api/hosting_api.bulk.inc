<?php
/**
 * @file
 * One task for many sites at once, as the panel's list of sites has it.
 *
 * The list asks no dialog and says nothing of a site it could not do; here each
 * one that is left out comes back with the reason. A run over some hundred sites
 * can take several calls: each says how far it came and what to send again.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.list');
module_load_include('inc', 'hosting_api', 'hosting_api.task');

/**
 * The most sites one call may name by their numbers.
 */
define('HOSTING_API_BULK_SITES', 100);

/**
 * How long one call goes on queuing, in seconds.
 */
define('HOSTING_API_BULK_SECONDS', 10);

/**
 * POST sites/tasks: queues a task for each of some sites, or for all a list has.
 */
function hosting_api_bulk_sites($request) {
  // What the panel's own list asks before it shows the actions.
  if (!user_access('view site') || !user_access('administer sites')) {
    hosting_api_refuse('not_allowed');
  }
  $body = $request['body'];
  $types = array('backup', 'delete', 'disable', 'enable', 'verify');
  $wrong = array();
  $type = isset($body['type']) ? $body['type'] : NULL;
  if (!in_array($type, $types, TRUE)) {
    $wrong['type'] = 'This has to be one of these words: ' . implode(', ', $types) . '.';
  }
  if (isset($body['next']) && !is_string($body['next'])) {
    $wrong['next'] = 'This takes the value of "next" from the answer before.';
  }
  if (isset($body['sites']) === isset($body['all'])) {
    $wrong['sites'] = 'Name the sites here, or in "all" the filters of a list.';
  }
  elseif (isset($body['sites'])) {
    $sites = $body['sites'];
    if (!is_array($sites) || !$sites || array_values($sites) !== $sites || array_filter($sites, 'is_int') !== $sites) {
      $wrong['sites'] = 'This has to be a list of numbers.';
    }
    elseif (count($sites) > HOSTING_API_BULK_SITES) {
      $wrong['sites'] = 'At most ' . HOSTING_API_BULK_SITES . ' at once.';
    }
  }
  elseif (!is_array($body['all'])) {
    $wrong['all'] = 'This has to be an object with the filters of the list.';
  }
  elseif (!isset($body['expect']) || !is_int($body['expect'])) {
    $wrong['expect'] = 'This field is needed: how many sites the list had.';
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }

  if (isset($body['sites'])) {
    $nids = array_unique($sites);
    sort($nids);
    $many = count($nids);
  }
  else {
    $many = $body['expect'];
    $nids = isset($body['next']) ? array() : hosting_api_bulk_listed($body['all'], $many);
  }
  hosting_api_bulk_check_confirm($type, $many, $body);
  if (isset($body['next'])) {
    // Those that were left, never what the list has by now.
    $nids = hosting_api_bulk_rest($body['next'], $type, $many);
  }

  $start = microtime(TRUE);
  $queued = 0;
  $left_out = array();
  $next = NULL;
  foreach ($nids as $i => $nid) {
    if (microtime(TRUE) - $start > HOSTING_API_BULK_SECONDS) {
      $next = hosting_api_bulk_next(array_slice($nids, $i), $type, $many);
      break;
    }
    if ($i % 50 === 0) {
      // Loaded together, and not all that are left at once.
      entity_get_controller('node')->resetCache();
      node_load_multiple(array_slice($nids, $i, 50));
    }
    $site = $nid > 0 ? node_load($nid) : FALSE;
    $why = hosting_api_bulk_refusal($site, $type);
    if ($why === '') {
      $task = hosting_add_task($nid, $type);
      $said = hosting_api_form_warnings();
      if (is_object($task) && !empty($task->nid)) {
        $queued++;
        continue;
      }
      $why = $said ? implode(' ', $said) : 'The panel did not queue it.';
    }
    $left_out[] = array(
      'site' => $site && $site->type === 'site' && node_access('view', $site) ? hosting_api_reference($nid) : array('nid' => $nid, 'name' => NULL),
      'why' => $why,
    );
  }
  return array(
    'object' => 0,
    'task' => 0,
    'data' => array(
      'queued' => $queued,
      'left_out' => $left_out,
      // GET tasks with this, the type and by=me is the run.
      'since' => REQUEST_TIME,
      'next' => $next,
    ),
  );
}

/**
 * What the next call sends to go on: the sites that are left, sealed for this
 * person, this type and the number that was confirmed.
 */
function hosting_api_bulk_next($nids, $type, $many) {
  $list = implode('.', $nids);
  $seal = hash_hmac('sha256', json_encode(array('bulk', (int) $GLOBALS['user']->uid, $type, $many, $list)), drupal_get_private_key());
  return substr($seal, 0, 32) . '.' . $list;
}

/**
 * The sites a call before this one has left.
 */
function hosting_api_bulk_rest($next, $type, $many) {
  $nids = array_map('intval', array_slice(explode('.', $next), 1));
  if (!$nids || !hash_equals(hosting_api_bulk_next($nids, $type, $many), $next)) {
    hosting_api_refuse('invalid', '', array('next' => 'This takes the value of "next" from the answer before, with the same body.'));
  }
  return $nids;
}

/**
 * The numbers of the sites a list has under some filters, the lowest first.
 *
 * @param int $expect
 *   How many there have to be.
 */
function hosting_api_bulk_listed($filters, $expect) {
  $known = array('name', 'state', 'kind', 'client', 'platform', 'profile');
  $names = array();
  $sent = array();
  foreach ($filters as $name => $value) {
    if (!in_array((string) $name, $known, TRUE)) {
      $names['all.' . $name] = 1;
    }
    elseif (!is_string($value) && !is_int($value)) {
      hosting_api_refuse('invalid', '', array('all.' . $name => 'This takes one value, as in the list.'));
    }
    $sent[$name] = is_int($value) ? (string) $value : $value;
  }
  hosting_api_check_names($names, array());
  $query = hosting_api_sites_query($sent);
  $state = hosting_api_word($sent, 'state', array('attention', 'running', 'failed', 'disabled', 'newer'));
  if ($state !== NULL) {
    hosting_api_sites_in_state($query, $state);
  }
  $nids = array_map('intval', $query->fields('n', array('nid'))->orderBy('n.nid')->execute()->fetchCol());
  if (count($nids) !== $expect) {
    hosting_api_refuse('changed', 'The list has changed since it was looked at.', array(), array('total' => count($nids)));
  }
  return $nids;
}

/**
 * Refuses to delete many sites until their number was typed.
 */
function hosting_api_bulk_check_confirm($type, $many, $body) {
  if ($type !== 'delete') {
    hosting_api_check_names(array_intersect_key($body, array('confirm' => 1)), array());
  }
  elseif (!isset($body['confirm']) || $body['confirm'] !== $many) {
    hosting_api_refuse('invalid', '', array('confirm' => 'Type how many sites are to be deleted, to confirm: ' . $many));
  }
}

/**
 * Why this task is not queued for this site now, or '' when it is.
 */
function hosting_api_bulk_refusal($site, $type) {
  if (!$site || $site->type !== 'site' || !node_access('view', $site)) {
    return 'There is no such site.';
  }
  if ($site->site_status == HOSTING_SITE_DELETED) {
    return 'The site is deleted.';
  }
  // Another change of the same site goes first. Let go at the request's end,
  // after everything is saved.
  if (!hosting_api_try_lock('hosting_api:object:' . $site->nid)) {
    return 'Something else is being changed about this site at the moment.';
  }
  $why = hosting_api_task_closed($site, $type);
  if ($why !== NULL) {
    return $why;
  }
  if (hosting_task_outstanding($site->nid, 'delete')) {
    return 'The site is being deleted.';
  }
  $done = array('enable' => HOSTING_SITE_ENABLED, 'disable' => HOSTING_SITE_DISABLED);
  if (isset($done[$type]) && $site->site_status == $done[$type]) {
    return $type === 'enable' ? 'The site is enabled already.' : 'The site is disabled already.';
  }
  return 'This task cannot be started for this site, or not by you.';
}
